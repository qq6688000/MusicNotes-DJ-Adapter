#import <UIKit/UIKit.h>
#ifdef MN_PREFS_STANDALONE
#define MNSettingsBase UIViewController
#else
#import <Preferences/PSViewController.h>
#define MNSettingsBase PSViewController
#endif

@interface MusicNotesRootListController : MNSettingsBase <UITableViewDataSource, UITableViewDelegate>
@property (nonatomic, copy) NSString *page;
@end
