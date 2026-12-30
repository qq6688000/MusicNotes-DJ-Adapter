#import <UIKit/UIKit.h>
#import "../../MusicNotesPrefs/MusicNotesRootListController.h"
#import <CoreFoundation/CoreFoundation.h>
@interface MusicNotesRootListController (QA)
- (void)flushPreferences;
@end
static NSMutableArray *failures; static NSUInteger assertions;
static void Check(BOOL c,NSString *message){++assertions;if(!c)[failures addObject:message];}
static NSArray *Descendants(UIView *view){NSMutableArray *result=[NSMutableArray arrayWithObject:view];for(UIView *child in view.subviews)[result addObjectsFromArray:Descendants(child)];return result;}
static UIButton *Button(UIView *view,NSString *identifier){for(UIView *child in Descendants(view))if([child isKindOfClass:UIButton.class]&&[child.accessibilityIdentifier isEqual:identifier])return (UIButton *)child;return nil;}
@interface QAApp : UIResponder <UIApplicationDelegate>
@property(strong,nonatomic) UIWindow *window;
@property(strong,nonatomic) UINavigationController *navigation;
@property(strong,nonatomic) NSString *directory;
@end
@implementation QAApp
- (BOOL)application:(UIApplication *)application didFinishLaunchingWithOptions:(NSDictionary *)options {
    (void)application;(void)options;failures=[NSMutableArray new];
    self.directory=[NSSearchPathForDirectoriesInDomains(NSDocumentDirectory,NSUserDomainMask,YES).firstObject stringByAppendingPathComponent:@"QA"];
    [[NSFileManager defaultManager] createDirectoryAtPath:self.directory withIntermediateDirectories:YES attributes:nil error:nil];
    NSDictionary *fixture=@{@"updated":@([[NSDate date] timeIntervalSince1970]),@"version":@"2.3.6",@"source":@"real-app-pcm",@"process":@"测试播放器",@"pid":@123,@"packets":@100,@"audioPackets":@95,@"packetRate":@5,@"sampleRate":@48000,@"pcmFrames":@480000,@"pcmRate":@48000,@"rms":@0.23,@"low":@0.48,@"mid":@0.32,@"high":@0.18};
    CFPreferencesSetAppValue(CFSTR("liveDiagnostics"),(__bridge CFDictionaryRef)fixture,CFSTR("com.ziggy.musicnotes"));CFPreferencesAppSynchronize(CFSTR("com.ziggy.musicnotes"));
    self.navigation=[[UINavigationController alloc] initWithRootViewController:[MusicNotesRootListController new]];
    self.window=[[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];self.window.rootViewController=self.navigation;[self.window makeKeyAndVisible];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,NSEC_PER_SEC),dispatch_get_main_queue(),^{[self runPages:0];});return YES;
}
- (void)save:(NSString *)name {
    [self.window layoutIfNeeded];UIGraphicsImageRenderer *renderer=[[UIGraphicsImageRenderer alloc] initWithSize:self.window.bounds.size];
    UIImage *image=[renderer imageWithActions:^(UIGraphicsImageRendererContext *context){[self.window.layer renderInContext:context.CGContext];}];
    [UIImagePNGRepresentation(image) writeToFile:[self.directory stringByAppendingPathComponent:[name stringByAppendingString:@".png"]] atomically:YES];
}
- (void)runPages:(NSUInteger)index {
    NSArray *pages=@[@"Root",@"Appearance",@"Motion",@"Placement",@"Diagnostics"];
    if(index==pages.count){[self finish];return;}
    MusicNotesRootListController *controller=[MusicNotesRootListController new];controller.page=pages[index];[self.navigation setViewControllers:@[controller] animated:NO];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,400*NSEC_PER_MSEC),dispatch_get_main_queue(),^{
        UITableView *table=[controller valueForKey:@"settingsTable"];[self save:pages[index]];
        for(NSInteger section=0;section<[table numberOfSections];++section)for(NSInteger row=0;row<[table numberOfRowsInSection:section];++row){
            NSIndexPath *path=[NSIndexPath indexPathForRow:row inSection:section];[table scrollToRowAtIndexPath:path atScrollPosition:UITableViewScrollPositionMiddle animated:NO];[table layoutIfNeeded];
            UITableViewCell *cell=[table cellForRowAtIndexPath:path];Check(cell!=nil,[NSString stringWithFormat:@"%@ row visible",pages[index]]);
            if([cell.accessoryView isKindOfClass:UISwitch.class]) {
                UISwitch *control=(UISwitch *)cell.accessoryView;BOOL before=control.on;
                [controller tableView:table didSelectRowAtIndexPath:path];Check(control.on!=before,@"whole row toggles its switch");
                [controller tableView:table didSelectRowAtIndexPath:path];Check(control.on==before,@"whole row restores its switch");
            }
            for(UIView *view in Descendants(cell.contentView)){
                Check(!view.hasAmbiguousLayout,[NSString stringWithFormat:@"%@ ambiguous %@",pages[index],view.class]);
                if([view isKindOfClass:UIButton.class]) {
                    Check(view.bounds.size.width>=43.9&&view.bounds.size.height>=43.9,[NSString stringWithFormat:@"%@ small button %@ %@",pages[index],view.accessibilityIdentifier,NSStringFromCGRect(view.bounds)]);
                    CGRect frame=[view convertRect:view.bounds toView:cell.contentView];Check(CGRectContainsRect(CGRectInset(cell.contentView.bounds,-1,-1),frame),[NSString stringWithFormat:@"%@ clipped button %@",pages[index],view.accessibilityIdentifier]);
                }
            }
            UISlider *slider=(UISlider *)[cell.contentView viewWithTag:712];
            if(slider){float before=slider.value;[Button(cell.contentView,[@"plus." stringByAppendingString:slider.accessibilityIdentifier]) sendActionsForControlEvents:UIControlEventTouchUpInside];Check(slider.value>before||before==slider.maximumValue,@"plus increases slider");
                [Button(cell.contentView,[@"minus." stringByAppendingString:slider.accessibilityIdentifier]) sendActionsForControlEvents:UIControlEventTouchUpInside];Check(fabs(slider.value-before)<0.011,@"minus restores slider");}
            for(NSString *choice in @[@"style.6",@"theme.2",@"renderQuality.0",@"preset.1"]){UIButton *button=Button(cell.contentView,choice);if(button){[button sendActionsForControlEvents:UIControlEventTouchUpInside];Check((button.accessibilityTraits&UIAccessibilityTraitSelected)!=0,[@"selection follows " stringByAppendingString:choice]);}}
        }
        [self save:[pages[index] stringByAppendingString:@"-bottom"]];
        if(index==0)for(NSInteger row=0;row<3;++row){
            [controller tableView:table didSelectRowAtIndexPath:[NSIndexPath indexPathForRow:row inSection:2]];
            Check(self.navigation.topViewController!=controller,@"settings link opens its detail page");
            [self.navigation popToViewController:controller animated:NO];
        }
        CGRect normal=self.navigation.view.frame;self.navigation.view.frame=CGRectMake(0,0,320,normal.size.height);[self.navigation.view layoutIfNeeded];
        for(NSInteger section=0;section<[table numberOfSections];++section)for(NSInteger row=0;row<[table numberOfRowsInSection:section];++row){[table scrollToRowAtIndexPath:[NSIndexPath indexPathForRow:row inSection:section] atScrollPosition:UITableViewScrollPositionMiddle animated:NO];[table layoutIfNeeded];for(UITableViewCell *cell in table.visibleCells)for(UIView *view in Descendants(cell.contentView))if([view isKindOfClass:UIButton.class])Check(view.bounds.size.width>=43.9&&view.bounds.size.height>=43.9,@"320pt button remains tappable");}
        self.navigation.view.frame=normal;[controller flushPreferences];dispatch_after(dispatch_time(DISPATCH_TIME_NOW,150*NSEC_PER_MSEC),dispatch_get_main_queue(),^{[self runPages:index+1];});
    });
}
- (void)finish {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,500*NSEC_PER_MSEC),dispatch_get_main_queue(),^{
        CFPreferencesAppSynchronize(CFSTR("com.ziggy.musicnotes"));CFPropertyListRef value=CFPreferencesCopyAppValue(CFSTR("renderQuality"),CFSTR("com.ziggy.musicnotes"));Check(value&&[(__bridge id)value integerValue]==0,@"quality choice persists");if(value)CFRelease(value);
        NSDictionary *report=@{@"assertions":@(assertions),@"failures":failures,@"note":@"Actual UIKit source, Simulator fixtures; not a phone capture."};NSData *json=[NSJSONSerialization dataWithJSONObject:report options:NSJSONWritingPrettyPrinted error:nil];[json writeToFile:[self.directory stringByAppendingPathComponent:@"report.json"] atomically:YES];NSLog(@"Settings QA: %lu checks, %lu failures",(unsigned long)assertions,(unsigned long)failures.count);
    });
}
@end
int main(int argc,char **argv){@autoreleasepool{return UIApplicationMain(argc,argv,nil,NSStringFromClass(QAApp.class));}}
