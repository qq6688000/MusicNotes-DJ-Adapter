#import "MusicNotesRootListController.h"
#import <CoreFoundation/CoreFoundation.h>
#import <dlfcn.h>
#import <spawn.h>
#import <unistd.h>
#import <math.h>

#define MN_DOMAIN CFSTR("com.ziggy.musicnotes")
#define MN_REQUEST CFSTR("com.ziggy.musicnotes/DiagnosticsRequest")

static UIColor *MNAccent(void) { return [UIColor colorWithRed:0.43 green:0.32 blue:0.91 alpha:1]; }
static dispatch_queue_t MNSettingsQueue(void) {
    static dispatch_queue_t queue; static dispatch_once_t once;
    dispatch_once(&once, ^{ queue=dispatch_queue_create("com.ziggy.musicnotes.settings-io",dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL,QOS_CLASS_UTILITY,0)); });
    return queue;
}
static NSMutableDictionary *MNSettingsValues(void) {
    static NSMutableDictionary *values;
    if (!values) {
        values=[@{@"enabled":@YES,@"showHome":@YES,@"showLock":@YES,@"hideWhenPaused":@YES,
            @"style":@6,@"theme":@0,@"flowing":@YES,@"size":@1.1,@"opacity":@0.9,
            @"motionIntensity":@1.9,@"impactStrength":@1.8,@"glowStrength":@1.4,@"colorSpeed":@1.0,
            @"renderQuality":@1,@"editUntil":@0,@"lockPosition":@NO} mutableCopy];
        CFPreferencesAppSynchronize(MN_DOMAIN);
        for (NSString *key in values.allKeys) {
            CFPropertyListRef value=CFPreferencesCopyAppValue((__bridge CFStringRef)key,MN_DOMAIN);
            if(value)values[key]=CFBridgingRelease(value);
        }
    }
    return values;
}
static void MNCommitSettings(NSDictionary *updates) {
    dispatch_async(MNSettingsQueue(), ^{
        for(NSString *key in updates) CFPreferencesSetAppValue((__bridge CFStringRef)key,(__bridge CFPropertyListRef)updates[key],MN_DOMAIN);
        CFPreferencesAppSynchronize(MN_DOMAIN);
        CFNotificationCenterPostNotification(CFNotificationCenterGetDarwinNotifyCenter(),CFSTR("com.ziggy.musicnotes/ReloadPrefs"),NULL,NULL,TRUE);
    });
}
static NSDictionary *MNRow(NSString *type,NSString *key,NSString *title,NSString *detail,NSString *icon) {
    return @{@"type":type?:@"",@"key":key?:@"",@"title":title?:@"",@"detail":detail?:@"",@"icon":icon?:@""};
}
static NSDictionary *MNSection(NSString *title,NSString *footer,NSArray *rows) {
    return @{@"title":title?:@"",@"footer":footer?:@"",@"rows":rows};
}
static NSString *MNJbRoot(void) {
    Dl_info info;
    if(dladdr((void *)MNJbRoot,&info)&&info.dli_fname) {
        NSString *path=[NSString stringWithUTF8String:info.dli_fname]; NSRange range=[path rangeOfString:@"/Library/"];
        if(range.location!=NSNotFound)return [path substringToIndex:range.location];
    }
    return [[NSFileManager defaultManager] fileExistsAtPath:@"/var/jb"]?@"/var/jb":nil;
}
static NSString *MNLogPath(void) {
    NSString *root=MNJbRoot(),*path=root?[root stringByAppendingString:@"/var/log/musicnotes.log"]:nil;
    if(path&&[[NSFileManager defaultManager] fileExistsAtPath:path])return path;
    return @"/tmp/musicnotes.log";
}

@interface MusicNotesRootListController ()
@property(nonatomic,strong) UITableView *settingsTable;
@property(nonatomic,strong) NSArray *sections;
@property(nonatomic,strong) NSDictionary *diagnostics;
@property(nonatomic,strong) NSMutableDictionary *pending;
@property(nonatomic,strong) NSTimer *writeTimer;
@property(nonatomic,strong) NSTimer *diagnosticsTimer;
@property(nonatomic,strong) UILabel *connectionLabel;
@end

@implementation MusicNotesRootListController
- (void)viewDidLoad {
    [super viewDidLoad];
    self.page=self.page?:@"Root"; self.pending=[NSMutableDictionary dictionary]; self.diagnostics=@{};
    self.view.backgroundColor=[UIColor systemGroupedBackgroundColor];
    self.view.tintColor=MNAccent();
    UINavigationBarAppearance *bar=[UINavigationBarAppearance new];[bar configureWithOpaqueBackground];
    bar.backgroundColor=[UIColor systemGroupedBackgroundColor];bar.titleTextAttributes=@{NSForegroundColorAttributeName:[UIColor labelColor]};
    self.navigationItem.standardAppearance=bar;self.navigationItem.scrollEdgeAppearance=bar;self.navigationItem.compactAppearance=bar;
    self.settingsTable=[[UITableView alloc] initWithFrame:CGRectZero style:UITableViewStyleInsetGrouped];
    self.settingsTable.translatesAutoresizingMaskIntoConstraints=NO;
    self.settingsTable.dataSource=self;self.settingsTable.delegate=self;
    self.settingsTable.backgroundColor=[UIColor systemGroupedBackgroundColor];
    self.settingsTable.estimatedRowHeight=68;
    [self.view addSubview:self.settingsTable];
    [NSLayoutConstraint activateConstraints:@[
        [self.settingsTable.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [self.settingsTable.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [self.settingsTable.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.settingsTable.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor]]];
    [self buildSections];
    if([self.page isEqualToString:@"Root"]) [self installHeader];
}
- (void)buildSections {
    NSString *page=self.page;
    if([page isEqualToString:@"Appearance"]) {
        self.title=@"外观与配色";
        self.sections=@[
            MNSection(@"可视化样式",@"点选后立即生效。",@[MNRow(@"styles",@"style",@"",@"",nil)]),
            MNSection(@"配色",@"关闭流光后，使用所选的固定配色。",@[
                MNRow(@"switch",@"flowing",@"流光霓虹",nil,nil),MNRow(@"themes",@"theme",nil,nil,nil)]),
            MNSection(@"尺寸与透明度",nil,@[
                MNRow(@"slider",@"size",@"浮层大小",nil,nil),MNRow(@"slider",@"opacity",@"不透明度",nil,nil)])];
    } else if([page isEqualToString:@"Motion"]) {
        self.title=@"律动与性能";
        self.sections=@[
            MNSection(@"流畅度",@"均衡：最高 60 帧；省电：30 帧。低电量模式自动使用 30 帧。",@[MNRow(@"quality",@"renderQuality",nil,nil,nil)]),
            MNSection(@"音乐响应",@"起伏和重拍仍由真实音乐驱动。",@[
                MNRow(@"slider",@"motionIntensity",@"起伏强度",nil,nil),MNRow(@"slider",@"impactStrength",@"重拍冲击",nil,nil)]),
            MNSection(@"霓虹效果",nil,@[
                MNRow(@"slider",@"glowStrength",@"霓虹亮度",nil,nil),MNRow(@"slider",@"colorSpeed",@"流光速度",nil,nil)])];
    } else if([page isEqualToString:@"Placement"]) {
        self.title=@"位置与点按";
        self.sections=@[
            MNSection(@"桌面拖动",@"单指点按和滑动直接穿透。在桌面用双指一起拖动音符或圆环，松手保存。锁定后关闭双指拖动。",@[
                MNRow(@"switch",@"lockPosition",@"锁定位置",nil,nil)]),
            MNSection(@"临时精调",@"回到桌面后，可在边框内单指拖动或双指缩放。60 秒后恢复上面的锁定设置。",@[
                MNRow(@"action",@"edit",@"开始精调",@"暂停播放时也可调整",@"hand.draw"),
                MNRow(@"action",@"finish",@"结束精调",@"恢复日常拖动设置",@"checkmark.circle")]),
            MNSection(@"一键对齐",@"会保留你的浮层样式和配色。",@[MNRow(@"positions",@"positionPreset",nil,nil,nil)])];
    } else if([page isEqualToString:@"Diagnostics"]) {
        self.title=@"连接与诊断";
        self.sections=@[
            MNSection(@"当前连接",nil,@[
                MNRow(@"diagnostic",@"version",@"运行版本",nil,nil),MNRow(@"diagnostic",@"source",@"音频连接",nil,nil),MNRow(@"diagnostic",@"process",@"播放器",nil,nil)]),
            MNSection(@"实时数据",@"仅在此页面刷新，滚动时暂停更新。",@[
                MNRow(@"diagnostic",@"packets",@"数据接收",nil,nil),MNRow(@"diagnostic",@"pcm",@"PCM 采样",nil,nil),
                MNRow(@"diagnostic",@"levels",@"能量与频段",nil,nil),MNRow(@"diagnostic",@"hooks",@"Hook 与格式",nil,nil)]),
            MNSection(@"导出与维护",nil,@[
                MNRow(@"action",@"copy",@"复制诊断日志",@"包含当前连接和采样状态",@"doc.on.doc"),
                MNRow(@"action",@"clear",@"清空日志",nil,@"trash"),
                MNRow(@"action",@"respring",@"重新加载 SpringBoard",@"安装新版后使用",@"arrow.clockwise")])];
    } else {
        self.title=@"MusicNotes";
        self.sections=@[
            MNSection(nil,nil,@[MNRow(@"switch",@"enabled",@"音乐可视化",nil,nil)]),
            MNSection(@"快速选择",nil,@[MNRow(@"presets",@"preset",nil,nil,nil)]),
            MNSection(@"调整效果",nil,@[
                MNRow(@"link",@"Appearance",@"外观与配色",@"样式、流光、大小",@"paintpalette"),
                MNRow(@"link",@"Motion",@"律动与性能",@"起伏、重拍、流畅度",@"waveform.path"),
                MNRow(@"link",@"Placement",@"位置与点按",@"位置对齐、拖动调整",@"hand.draw")]),
            MNSection(@"显示范围",nil,@[
                MNRow(@"switch",@"showHome",@"在桌面显示",nil,nil),MNRow(@"switch",@"showLock",@"在锁屏显示",nil,nil),
                MNRow(@"switch",@"hideWhenPaused",@"暂停时隐藏",nil,nil)]),
            MNSection(nil,@"MusicNotes 2.3.6 · 随音乐律动",@[MNRow(@"link",@"Diagnostics",@"连接与诊断",@"查看取音状态和日志",@"checkmark.circle")])];
    }
}
- (void)installHeader {
    UIView *header=[[UIView alloc] initWithFrame:CGRectMake(0,0,320,[[UIFontMetrics defaultMetrics] scaledValueForValue:136])];
    UILabel *title=[self label:@"MusicNotes" style:UIFontTextStyleLargeTitle];title.font=[[UIFontMetrics defaultMetrics] scaledFontForFont:[UIFont systemFontOfSize:30 weight:UIFontWeightBold]];
    UILabel *subtitle=[self label:@"让音乐看得见" style:UIFontTextStyleSubheadline];subtitle.textColor=[UIColor secondaryLabelColor];
    self.connectionLabel=[self label:@"正在读取音乐连接…" style:UIFontTextStyleCaption1];self.connectionLabel.textColor=MNAccent();
    UIImageView *icon=[[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"waveform.circle.fill"]];
    icon.tintColor=MNAccent();icon.contentMode=UIViewContentModeScaleAspectFit;
    UIStackView *text=[[UIStackView alloc] initWithArrangedSubviews:@[title,subtitle,self.connectionLabel]];text.axis=UILayoutConstraintAxisVertical;text.spacing=5;
    UIStackView *stack=[[UIStackView alloc] initWithArrangedSubviews:@[text,icon]];stack.spacing=16;stack.alignment=UIStackViewAlignmentCenter;
    stack.translatesAutoresizingMaskIntoConstraints=NO;[header addSubview:stack];
    [NSLayoutConstraint activateConstraints:@[[stack.leadingAnchor constraintEqualToAnchor:header.leadingAnchor constant:24],
        [stack.trailingAnchor constraintEqualToAnchor:header.trailingAnchor constant:-24],[stack.topAnchor constraintEqualToAnchor:header.topAnchor constant:16],
        [icon.widthAnchor constraintEqualToConstant:58],[icon.heightAnchor constraintEqualToConstant:58]]];
    self.settingsTable.tableHeaderView=header;
}
- (UILabel *)label:(NSString *)text style:(UIFontTextStyle)style {
    UILabel *label=[UILabel new];label.text=text;label.font=[UIFont preferredFontForTextStyle:style];
    label.adjustsFontForContentSizeCategory=YES;label.numberOfLines=0;return label;
}
- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];(void)MNSettingsValues();
    // A pinch in SpringBoard can change size while Preferences remains alive.
    __weak typeof(self) weakSelf=self;NSNumber *sizeAtRequest=MNSettingsValues()[@"size"];
    dispatch_async(MNSettingsQueue(),^{
        CFPreferencesAppSynchronize(MN_DOMAIN);
        CFPropertyListRef value=CFPreferencesCopyAppValue(CFSTR("size"),MN_DOMAIN);
        NSNumber *size=value?CFBridgingRelease(value):nil;
        dispatch_async(dispatch_get_main_queue(),^{
            typeof(self) self=weakSelf;if(!self||!self.view.window||self.pending[@"size"]||![MNSettingsValues()[@"size"] isEqual:sizeAtRequest])return;
            if([size isKindOfClass:[NSNumber class]]) {MNSettingsValues()[@"size"]=size;[self refreshControlStates];}
        });
    });
    if([self.page isEqualToString:@"Diagnostics"]) {
        self.diagnosticsTimer=[NSTimer scheduledTimerWithTimeInterval:1 target:self selector:@selector(refreshDiagnostics) userInfo:nil repeats:YES];
        // Default run-loop mode intentionally defers updates while dragging.
    }
    [self refreshDiagnostics];[self refreshControlStates];
}
- (void)viewWillDisappear:(BOOL)animated {
    [self.diagnosticsTimer invalidate];self.diagnosticsTimer=nil;
    [self flushPreferences];[super viewWillDisappear:animated];
}
- (void)refreshDiagnostics {
    if(self.settingsTable.dragging||self.settingsTable.decelerating)return;
    CFNotificationCenterPostNotification(CFNotificationCenterGetDarwinNotifyCenter(),MN_REQUEST,NULL,NULL,TRUE);
    __weak typeof(self) weakSelf=self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,250*NSEC_PER_MSEC),MNSettingsQueue(),^{
        CFPreferencesAppSynchronize(MN_DOMAIN);
        CFPropertyListRef value=CFPreferencesCopyAppValue(CFSTR("liveDiagnostics"),MN_DOMAIN);
        id snapshot=value?CFBridgingRelease(value):nil;
        NSDictionary *d=[snapshot isKindOfClass:[NSDictionary class]]?snapshot:@{};
        dispatch_async(dispatch_get_main_queue(),^{
            typeof(self) self=weakSelf;if(!self||!self.view.window||self.settingsTable.dragging||self.settingsTable.decelerating)return;
            self.diagnostics=d;self.connectionLabel.text=[self connectionSummary];
            for(UITableViewCell *cell in self.settingsTable.visibleCells) {
                UILabel *valueLabel=[cell.contentView viewWithTag:710];
                if(valueLabel)valueLabel.text=[self diagnosticValue:cell.accessibilityIdentifier];
            }
        });
    });
}
- (NSString *)connectionSummary {
    NSDictionary *d=self.diagnostics;NSString *source=d[@"source"]?:@"";
    if(!d[@"updated"]||[[NSDate date] timeIntervalSince1970]-[d[@"updated"] doubleValue]>15)return @"● 等待实时音乐状态";
    if([source isEqualToString:@"real-app-pcm"]||[source isEqualToString:@"real-msh2"])return @"● 已连接真实音乐";
    if([source isEqualToString:@"paused"])return @"● 已暂停 · 等待播放";
    return @"● 等待音乐连接";
}
- (NSString *)diagnosticValue:(NSString *)key {
    NSDictionary *d=self.diagnostics;
    if([key isEqualToString:@"version"])return [NSString stringWithFormat:@"设置 2.3.6 · 浮层 %@",d[@"version"]?:@"等待连接"];
    if(!d.count)return @"等待实时状态…";
    if(!d[@"updated"]||[[NSDate date] timeIntervalSince1970]-[d[@"updated"] doubleValue]>15)return @"状态已过期，等待浮层更新…";
    if([key isEqualToString:@"source"]) {
        NSDictionary *names=@{@"real-app-pcm":@"播放器 PCM 已连接",@"real-msh2":@"系统音频已连接",@"paused":@"已暂停，等待播放",
            @"app-waiting-pcm":@"播放器已注入，等待 PCM",@"app-hook-unavailable":@"播放器已注入，Hook 引擎不可用",@"silence":@"已连接，当前静音"};
        return names[d[@"source"]]?:@"等待真实音频";
    }
    if([key isEqualToString:@"process"])return [NSString stringWithFormat:@"%@ · PID %@",[d[@"process"] length]?d[@"process"]:@"等待播放器",d[@"pid"]?:@0];
    if([key isEqualToString:@"packets"])return [NSString stringWithFormat:@"%@ 包 · %.0f 包/秒\n音频帧 %@",d[@"packets"]?:@0,[d[@"packetRate"] doubleValue],d[@"audioPackets"]?:@0];
    if([key isEqualToString:@"pcm"])return [NSString stringWithFormat:@"%@ 帧 · %.0f Hz\n%.0f 帧/秒",d[@"pcmFrames"]?:@0,[d[@"sampleRate"] doubleValue],[d[@"pcmRate"] doubleValue]];
    if([key isEqualToString:@"levels"])return [NSString stringWithFormat:@"RMS %.3f · 变化 %.4f\n低 %.2f / 中 %.2f / 高 %.2f",[d[@"rms"] doubleValue],[d[@"delta"] doubleValue],[d[@"low"] doubleValue],[d[@"mid"] doubleValue],[d[@"high"] doubleValue]];
    return [NSString stringWithFormat:@"Hook 0x%X · 路径 %@\n回调 %@ · 格式缺失 %@",[d[@"hookMask"] unsignedIntValue],d[@"method"]?:@0,d[@"callbacks"]?:@0,d[@"formatMisses"]?:@0];
}
- (NSInteger)numberOfSectionsInTableView:(UITableView *)tableView {(void)tableView;return self.sections.count;}
- (NSInteger)tableView:(UITableView *)tableView numberOfRowsInSection:(NSInteger)section {(void)tableView;return [self.sections[section][@"rows"] count];}
- (NSString *)tableView:(UITableView *)tableView titleForHeaderInSection:(NSInteger)section {(void)tableView;return self.sections[section][@"title"];}
- (NSString *)tableView:(UITableView *)tableView titleForFooterInSection:(NSInteger)section {(void)tableView;return self.sections[section][@"footer"];}
- (NSDictionary *)rowAt:(NSIndexPath *)indexPath {return self.sections[indexPath.section][@"rows"][indexPath.row];}
- (CGFloat)tableView:(UITableView *)tableView heightForRowAtIndexPath:(NSIndexPath *)indexPath {
    (void)tableView;NSString *type=[self rowAt:indexPath][@"type"];
    double height=68;
    if([type isEqualToString:@"switch"])height=56;
    else if([type isEqualToString:@"styles"])height=392;
    else if([type isEqualToString:@"themes"])height=148;
    else if([type isEqualToString:@"positions"])height=204;
    else if([type isEqualToString:@"slider"])height=112;
    else if([type isEqualToString:@"presets"]||[type isEqualToString:@"quality"])height=80;
    else if([type isEqualToString:@"diagnostic"])height=94;
    return [[UIFontMetrics defaultMetrics] scaledValueForValue:height];
}
- (void)pin:(UIView *)content to:(UIView *)parent inset:(CGFloat)inset {
    content.translatesAutoresizingMaskIntoConstraints=NO;[parent addSubview:content];
    [NSLayoutConstraint activateConstraints:@[[content.leadingAnchor constraintEqualToAnchor:parent.leadingAnchor constant:inset],
        [content.trailingAnchor constraintEqualToAnchor:parent.trailingAnchor constant:-inset],
        [content.topAnchor constraintEqualToAnchor:parent.topAnchor constant:12],[content.bottomAnchor constraintEqualToAnchor:parent.bottomAnchor constant:-12]]];
}
- (UITableViewCell *)tableView:(UITableView *)tableView cellForRowAtIndexPath:(NSIndexPath *)indexPath {
    NSDictionary *row=[self rowAt:indexPath];NSString *type=row[@"type"],*key=row[@"key"];
    NSString *identifier=[NSString stringWithFormat:@"%@.%@",type,key];
    UITableViewCell *cell=[tableView dequeueReusableCellWithIdentifier:identifier];
    if(!cell) {
        cell=[[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:identifier];
        cell.backgroundColor=[UIColor secondarySystemGroupedBackgroundColor];cell.selectionStyle=UITableViewCellSelectionStyleNone;
        cell.textLabel.font=[UIFont preferredFontForTextStyle:UIFontTextStyleBody];cell.textLabel.adjustsFontForContentSizeCategory=YES;
        cell.detailTextLabel.font=[UIFont preferredFontForTextStyle:UIFontTextStyleCaption1];cell.detailTextLabel.textColor=[UIColor secondaryLabelColor];
        cell.detailTextLabel.numberOfLines=2;cell.detailTextLabel.adjustsFontForContentSizeCategory=YES;
        if([type isEqualToString:@"slider"]) [self buildSlider:row cell:cell];
        else if([@[@"styles",@"themes",@"positions",@"presets",@"quality"] containsObject:type]) [self buildButtons:row cell:cell];
        else if([type isEqualToString:@"diagnostic"]) {
            cell.accessibilityIdentifier=key;
            UILabel *title=[self label:row[@"title"] style:UIFontTextStyleCaption1];title.textColor=[UIColor secondaryLabelColor];
            [title setContentHuggingPriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisVertical];
            UILabel *value=[self label:[self diagnosticValue:key] style:UIFontTextStyleSubheadline];value.tag=710;value.numberOfLines=3;
            UIStackView *stack=[[UIStackView alloc] initWithArrangedSubviews:@[title,value]];stack.axis=UILayoutConstraintAxisVertical;stack.spacing=5;
            [self pin:stack to:cell.contentView inset:16];
        } else {
            cell.textLabel.text=row[@"title"];cell.detailTextLabel.text=row[@"detail"];
            if([row[@"icon"] length]) {cell.imageView.image=[UIImage systemImageNamed:row[@"icon"]];cell.imageView.tintColor=MNAccent();}
            if([type isEqualToString:@"switch"]) {
                UISwitch *control=[UISwitch new];control.onTintColor=MNAccent();control.accessibilityIdentifier=key;
                control.on=[MNSettingsValues()[key] boolValue];[control addTarget:self action:@selector(switchChanged:) forControlEvents:UIControlEventValueChanged];cell.accessoryView=control;
            } else {cell.accessoryType=[type isEqualToString:@"link"]?UITableViewCellAccessoryDisclosureIndicator:UITableViewCellAccessoryNone;cell.selectionStyle=UITableViewCellSelectionStyleDefault;}
        }
    }
    return cell;
}
- (void)buildButtons:(NSDictionary *)row cell:(UITableViewCell *)cell {
    NSString *type=row[@"type"],*key=row[@"key"];NSArray *titles,*icons,*choices=nil;
    NSInteger columns=2;
    if([type isEqualToString:@"styles"]) {titles=@[@"视频同款",@"自定义视频",@"炫彩圆环",@"频谱条",@"跳动音符",@"直线波点",@"波浪线",@"放射星形"];icons=@[@"bolt.circle",@"rectangle.inset.filled",@"circle.dotted",@"chart.bar.fill",@"music.note",@"ellipsis",@"waveform.path",@"sun.max"];choices=@[@6,@7,@0,@1,@2,@3,@4,@5];}
    else if([type isEqualToString:@"themes"]) {titles=@[@"彩虹",@"霓虹",@"火焰",@"海洋"];icons=@[];}
    else if([type isEqualToString:@"positions"]) {titles=@[@"左侧",@"右侧",@"顶部",@"底部",@"居中",@"默认位置"];icons=@[];}
    else if([type isEqualToString:@"quality"]) {titles=@[@"省电",@"均衡",@"清晰"];icons=@[];columns=3;}
    else {titles=@[@"柔和",@"动感",@"炸场"];icons=@[];columns=3;}
    UIStackView *vertical=[UIStackView new];vertical.axis=UILayoutConstraintAxisVertical;vertical.spacing=8;vertical.distribution=UIStackViewDistributionFillEqually;
    for(NSUInteger start=0;start<titles.count;start+=columns) {
        UIStackView *line=[UIStackView new];line.axis=UILayoutConstraintAxisHorizontal;line.spacing=8;line.distribution=UIStackViewDistributionFillEqually;
        for(NSUInteger i=start;i<MIN(start+columns,titles.count);++i) {
            UIButton *button=[UIButton buttonWithType:UIButtonTypeSystem];UIButtonConfiguration *configuration=[UIButtonConfiguration filledButtonConfiguration];
            configuration.title=titles[i];configuration.cornerStyle=UIButtonConfigurationCornerStyleMedium;
            if(i<icons.count){configuration.image=[UIImage systemImageNamed:icons[i]];configuration.imagePlacement=NSDirectionalRectEdgeTop;configuration.imagePadding=5;}
            configuration.titleTextAttributesTransformer=^NSDictionary *(NSDictionary *attributes) {NSMutableDictionary *result=[attributes mutableCopy];result[NSFontAttributeName]=[UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];return result;};
            button.configuration=configuration;button.accessibilityIdentifier=[NSString stringWithFormat:@"%@.%lu",key,(unsigned long)(choices?[choices[i] unsignedIntegerValue]:i)];
            [button addTarget:self action:@selector(choicePressed:) forControlEvents:UIControlEventTouchUpInside];
            [line addArrangedSubview:button];[self decorateChoice:button];
        }
        [vertical addArrangedSubview:line];
    }
    [self pin:vertical to:cell.contentView inset:12];
}
- (NSArray *)sliderBounds:(NSString *)key {
    NSDictionary *ranges=@{@"size":@[@0.5,@2.0],@"opacity":@[@0.2,@1.0],@"motionIntensity":@[@0.5,@3.0],@"impactStrength":@[@0.5,@3.0],@"glowStrength":@[@0.3,@2.0],@"colorSpeed":@[@0.0,@2.0]};
    return ranges[key]?:@[@0,@1];
}
- (void)buildSlider:(NSDictionary *)row cell:(UITableViewCell *)cell {
    NSString *key=row[@"key"];
    UILabel *title=[self label:row[@"title"] style:UIFontTextStyleBody];
    UILabel *value=[self label:[NSString stringWithFormat:@"%.2f",[MNSettingsValues()[key] doubleValue]] style:UIFontTextStyleSubheadline];value.tag=711;value.textAlignment=NSTextAlignmentRight;value.textColor=MNAccent();
    UIStackView *heading=[[UIStackView alloc] initWithArrangedSubviews:@[title,value]];heading.axis=UILayoutConstraintAxisHorizontal;heading.distribution=UIStackViewDistributionEqualSpacing;
    UISlider *slider=[UISlider new];slider.accessibilityIdentifier=key;slider.minimumTrackTintColor=MNAccent();slider.tag=712;
    NSArray *bounds=[self sliderBounds:key];slider.minimumValue=[bounds[0] floatValue];slider.maximumValue=[bounds[1] floatValue];slider.value=[MNSettingsValues()[key] floatValue];
    [slider addTarget:self action:@selector(sliderChanged:) forControlEvents:UIControlEventValueChanged];
    [slider addTarget:self action:@selector(flushPreferences) forControlEvents:UIControlEventTouchUpInside|UIControlEventTouchUpOutside|UIControlEventTouchCancel];
    UIButton *minus=[UIButton buttonWithType:UIButtonTypeSystem],*plus=[UIButton buttonWithType:UIButtonTypeSystem];
    [minus setImage:[UIImage systemImageNamed:@"minus.circle"] forState:UIControlStateNormal];[plus setImage:[UIImage systemImageNamed:@"plus.circle"] forState:UIControlStateNormal];
    minus.accessibilityIdentifier=[@"minus." stringByAppendingString:key];plus.accessibilityIdentifier=[@"plus." stringByAppendingString:key];
    minus.accessibilityLabel=[@"减小" stringByAppendingString:row[@"title"]];plus.accessibilityLabel=[@"增大" stringByAppendingString:row[@"title"]];
    [minus addTarget:self action:@selector(stepSlider:) forControlEvents:UIControlEventTouchUpInside];[plus addTarget:self action:@selector(stepSlider:) forControlEvents:UIControlEventTouchUpInside];
    [NSLayoutConstraint activateConstraints:@[[minus.widthAnchor constraintEqualToConstant:44],[minus.heightAnchor constraintEqualToConstant:44],[plus.widthAnchor constraintEqualToConstant:44],[plus.heightAnchor constraintEqualToConstant:44]]];
    UIStackView *track=[[UIStackView alloc] initWithArrangedSubviews:@[minus,slider,plus]];track.axis=UILayoutConstraintAxisHorizontal;track.spacing=4;track.alignment=UIStackViewAlignmentCenter;
    UIStackView *stack=[[UIStackView alloc] initWithArrangedSubviews:@[heading,track]];stack.axis=UILayoutConstraintAxisVertical;stack.spacing=8;
    [self pin:stack to:cell.contentView inset:12];
}
- (UIView *)ancestorCell:(UIView *)view {while(view&&![view isKindOfClass:[UITableViewCell class]])view=view.superview;return view;}
- (void)setValue:(NSNumber *)value forSetting:(NSString *)key {
    MNSettingsValues()[key]=value;self.pending[key]=value;
    if(!self.writeTimer) {
        self.writeTimer=[NSTimer timerWithTimeInterval:0.12 target:self selector:@selector(flushPreferences) userInfo:nil repeats:NO];
        [[NSRunLoop mainRunLoop] addTimer:self.writeTimer forMode:NSRunLoopCommonModes];
    }
}
- (void)flushPreferences {
    [self.writeTimer invalidate];self.writeTimer=nil;
    if(!self.pending.count)return;NSDictionary *updates=[self.pending copy];[self.pending removeAllObjects];MNCommitSettings(updates);
}
- (void)switchChanged:(UISwitch *)sender {
    [self setValue:@(sender.on) forSetting:sender.accessibilityIdentifier];
    if([sender.accessibilityIdentifier isEqualToString:@"lockPosition"]) [self setValue:@0 forSetting:@"editUntil"];
    [self flushPreferences];
}
- (void)sliderChanged:(UISlider *)sender {
    double value=round(sender.value*100)/100;[self setValue:@(value) forSetting:sender.accessibilityIdentifier];
    UILabel *label=[[self ancestorCell:sender] viewWithTag:711];label.text=[NSString stringWithFormat:@"%.2f",value];
}
- (void)stepSlider:(UIButton *)sender {
    UISlider *slider=[[self ancestorCell:sender] viewWithTag:712];double step=[slider.accessibilityIdentifier isEqualToString:@"opacity"]?0.05:0.1;
    slider.value=MIN(MAX(slider.value+([sender.accessibilityIdentifier hasPrefix:@"minus"]?-step:step),slider.minimumValue),slider.maximumValue);
    [self sliderChanged:slider];[self flushPreferences];
}
- (void)choicePressed:(UIButton *)sender {
    NSArray *parts=[sender.accessibilityIdentifier componentsSeparatedByString:@"."];NSString *key=parts[0];NSInteger selected=[parts[1] integerValue];
    if([key isEqualToString:@"preset"]) {
        NSArray *settings=@[@[@0.8,@0.7,@0.7,@0.35],@[@1.3,@1.2,@1.0,@0.7],@[@1.9,@1.8,@1.4,@1.0]];
        NSArray *keys=@[@"motionIntensity",@"impactStrength",@"glowStrength",@"colorSpeed"];
        for(NSUInteger i=0;i<keys.count;++i)[self setValue:settings[selected][i] forSetting:keys[i]];
    } else if([key isEqualToString:@"positionPreset"]) {
        if(selected==5){[self setValue:@0.5 forSetting:@"posX"];[self setValue:@0.75 forSetting:@"posY"];[self setValue:@0 forSetting:key];}
        else [self setValue:@(selected+1) forSetting:key];
        UIAccessibilityPostNotification(UIAccessibilityAnnouncementNotification,@"已更新浮层位置");
    } else [self setValue:@(selected) forSetting:key];
    [self flushPreferences];[self refreshControlStates];
}
- (BOOL)isChoiceSelected:(UIButton *)button {
    NSArray *parts=[button.accessibilityIdentifier componentsSeparatedByString:@"."];if(parts.count!=2)return NO;
    NSString *key=parts[0];NSInteger selected=[parts[1] integerValue];
    if([key isEqualToString:@"preset"]) {
        NSArray *values=@[@[@0.8,@0.7,@0.7,@0.35],@[@1.3,@1.2,@1.0,@0.7],@[@1.9,@1.8,@1.4,@1.0]];
        NSArray *keys=@[@"motionIntensity",@"impactStrength",@"glowStrength",@"colorSpeed"];
        for(NSUInteger i=0;i<keys.count;++i)if(fabs([MNSettingsValues()[keys[i]] doubleValue]-[values[selected][i] doubleValue])>=0.02)return NO;
        return YES;
    }
    if([key isEqualToString:@"positionPreset"])return NO;
    return [MNSettingsValues()[key] integerValue]==selected;
}
- (void)decorateChoice:(UIButton *)button {
    BOOL selected=[self isChoiceSelected:button];UIButtonConfiguration *configuration=button.configuration;
    configuration.baseBackgroundColor=selected?MNAccent():[UIColor tertiarySystemFillColor];
    configuration.baseForegroundColor=selected?[UIColor whiteColor]:[UIColor labelColor];button.configuration=configuration;
    button.accessibilityTraits=UIAccessibilityTraitButton|(selected?UIAccessibilityTraitSelected:0);
}
- (void)refreshDescendants:(UIView *)view {
    for(UIView *child in view.subviews) {
        if([child isKindOfClass:[UIButton class]]&&[[child accessibilityIdentifier] containsString:@"."]&&((UIButton *)child).configuration)[self decorateChoice:(UIButton *)child];
        if([child isKindOfClass:[UISwitch class]])((UISwitch *)child).on=[MNSettingsValues()[child.accessibilityIdentifier] boolValue];
        [self refreshDescendants:child];
    }
}
- (void)refreshControlStates {
    for(UITableViewCell *cell in self.settingsTable.visibleCells) {
        [self refreshDescendants:cell];
        UISlider *slider=[cell.contentView viewWithTag:712];
        if(slider&&!slider.tracking) {
            slider.value=[MNSettingsValues()[slider.accessibilityIdentifier] floatValue];
            UILabel *label=[cell.contentView viewWithTag:711];label.text=[NSString stringWithFormat:@"%.2f",slider.value];
        }
    }
}
- (void)tableView:(UITableView *)tableView didSelectRowAtIndexPath:(NSIndexPath *)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];NSDictionary *row=[self rowAt:indexPath];
    if([row[@"type"] isEqualToString:@"switch"]) {
        UISwitch *control=(UISwitch *)[tableView cellForRowAtIndexPath:indexPath].accessoryView;
        [control setOn:!control.on animated:YES];[self switchChanged:control];return;
    }
    if([row[@"type"] isEqualToString:@"link"]) {
        [self flushPreferences];MusicNotesRootListController *controller=[MusicNotesRootListController new];controller.page=row[@"key"];
        [self.navigationController pushViewController:controller animated:YES];return;
    }
    if(![row[@"type"] isEqualToString:@"action"])return;
    NSString *key=row[@"key"];
    if([key isEqualToString:@"edit"]||[key isEqualToString:@"finish"]) {
        BOOL editing=[key isEqualToString:@"edit"];
        [self setValue:editing?@([[NSDate date] timeIntervalSince1970]+60):@0 forSetting:@"editUntil"];[self flushPreferences];
        [self alert:editing?@"已开始精调":@"已结束精调" message:editing?@"现在回到桌面，在边框内单指拖动或双指缩放。60 秒后恢复日常拖动设置。":@"已恢复日常拖动设置。"];
    } else if([key isEqualToString:@"copy"]) [self copyDiagnostics];
    else if([key isEqualToString:@"clear"]) dispatch_async(MNSettingsQueue(),^{[@"" writeToFile:MNLogPath() atomically:NO encoding:NSUTF8StringEncoding error:nil];});
    else if([key isEqualToString:@"respring"]) [self respring];
}
- (void)alert:(NSString *)title message:(NSString *)message {
    UIAlertController *alert=[UIAlertController alertControllerWithTitle:title message:message preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"好" style:UIAlertActionStyleDefault handler:nil]];[self presentViewController:alert animated:YES completion:nil];
}
- (void)copyDiagnostics {
    NSDictionary *snapshot=self.diagnostics;__weak typeof(self) weakSelf=self;
    dispatch_async(MNSettingsQueue(),^{
        NSData *json=[NSJSONSerialization dataWithJSONObject:snapshot options:NSJSONWritingPrettyPrinted error:nil];
        NSString *state=json?[[NSString alloc] initWithData:json encoding:NSUTF8StringEncoding]:@"{}";
        NSString *log=[NSString stringWithContentsOfFile:MNLogPath() encoding:NSUTF8StringEncoding error:nil]?:@"暂无日志";
        NSString *text=[NSString stringWithFormat:@"MusicNotes 2.3.6\n%@\n\n%@",state,log];
        dispatch_async(dispatch_get_main_queue(),^{[UIPasteboard generalPasteboard].string=text;[weakSelf alert:@"已复制诊断" message:@"已包含当前连接、采样状态和日志。"];} );
    });
}
- (void)respring {
    NSString *root=MNJbRoot();NSArray *paths=@[root?[root stringByAppendingString:@"/usr/bin/sbreload"]:@"/usr/bin/sbreload",@"/usr/bin/sbreload",@"/var/jb/usr/bin/killall",@"/usr/bin/killall"];
    for(NSString *path in paths) {
        if(access(path.UTF8String,X_OK)!=0)continue;
        pid_t pid=0;BOOL reload=[path hasSuffix:@"sbreload"];
        char *const reloadArgs[]={"sbreload",NULL};char *const killArgs[]={"killall","-9","SpringBoard",NULL};
        if(posix_spawn(&pid,path.UTF8String,NULL,NULL,reload?reloadArgs:killArgs,NULL)==0)return;
    }
}
@end
