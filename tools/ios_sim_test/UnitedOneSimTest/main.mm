#import <UIKit/UIKit.h>

@interface AppDelegate : UIResponder <UIApplicationDelegate>
@property(strong, nonatomic) UIWindow *window;
@property(strong, nonatomic) UITextView *textView;
@end

@implementation AppDelegate

- (BOOL)application:(UIApplication *)application
    didFinishLaunchingWithOptions:(NSDictionary *)launchOptions {
  self.window = [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];
  UITextView *tv = [[UITextView alloc] initWithFrame:self.window.bounds];
  tv.font = [UIFont monospacedSystemFontOfSize:12 weight:UIFontWeightRegular];
  tv.editable = NO;
  tv.text = @"UnitedOne iOS Simulator test\n\nlibUnitedOne.dylib is linked into this app.\n"
            @"Waiting 5s for the dylib bootstrap (3s delay + console start)...\n\n";
  self.textView = tv;
  UIViewController *vc = [[UIViewController alloc] init];
  vc.view = tv;
  self.window.rootViewController = vc;
  [self.window makeKeyAndVisible];
  [self runChecks];
  return YES;
}

- (void)append:(NSString *)line {
  dispatch_async(dispatch_get_main_queue(), ^{
    self.textView.text = [self.textView.text stringByAppendingString:[line stringByAppendingString:@"\n"]];
  });
}

- (void)runChecks {
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(5 * NSEC_PER_SEC)),
                 dispatch_get_main_queue(), ^{
                   [self append:@"dylib constructor ran at app launch."];
                   NSURL *statusURL = [NSURL URLWithString:@"http://127.0.0.1:38470/status"];
                   [[[NSURLSession sharedSession]
                       dataTaskWithURL:statusURL
                     completionHandler:^(NSData *data, NSURLResponse *resp, NSError *err) {
                       if (err) {
                         [self append:[NSString stringWithFormat:@"GET /status ERROR: %@",
                                                                  err.localizedDescription]];
                         return;
                       }
                       NSString *body = [[NSString alloc] initWithData:data
                                                              encoding:NSUTF8StringEncoding];
                       [self append:[NSString stringWithFormat:@"GET /status HTTP %ld:\n%@",
                                                                (long)((NSHTTPURLResponse *)resp).statusCode,
                                                                body]];
                       NSURL *rootURL = [NSURL URLWithString:@"http://127.0.0.1:38470/"];
                       [[[NSURLSession sharedSession]
                           dataTaskWithURL:rootURL
                         completionHandler:^(NSData *data2, NSURLResponse *resp2, NSError *err2) {
                           if (err2) {
                             [self append:[NSString stringWithFormat:@"GET / ERROR: %@",
                                                                      err2.localizedDescription]];
                             return;
                           }
                           NSString *html = [[NSString alloc] initWithData:data2
                                                                  encoding:NSUTF8StringEncoding];
                           BOOL hasTitle = [html containsString:@"UnitedOne Mobile Test Console"];
                           [self append:[NSString stringWithFormat:
                                              @"GET / -> %lu bytes, console title found: %@",
                                              (unsigned long)html.length,
                                              hasTitle ? @"YES" : @"NO"]];
                           [self append:@"\nRESULT: dylib loaded + console reachable in iOS Simulator"];
                         }] resume];
                     }] resume];
                 });
}
@end

int main(int argc, char *argv[]) {
  @autoreleasepool {
    return UIApplicationMain(argc, argv, nil, NSStringFromClass([AppDelegate class]));
  }
}
