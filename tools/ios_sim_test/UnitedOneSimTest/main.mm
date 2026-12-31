#import <UIKit/UIKit.h>
#import <dlfcn.h>

@interface AppDelegate : UIResponder <UIApplicationDelegate>
@property(strong, nonatomic) UIWindow *window;
@property(strong, nonatomic) UITextView *textView;
@property(assign, nonatomic) int attempts;
@end

@implementation AppDelegate

- (BOOL)application:(UIApplication *)application
    didFinishLaunchingWithOptions:(NSDictionary *)launchOptions {
  self.window = [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];
  UITextView *tv = [[UITextView alloc] initWithFrame:self.window.bounds];
  tv.font = [UIFont monospacedSystemFontOfSize:11 weight:UIFontWeightRegular];
  tv.editable = NO;
  tv.text = @"UnitedOne iOS Simulator test\n\n";
  self.textView = tv;
  UIViewController *vc = [[UIViewController alloc] init];
  vc.view = tv;
  self.window.rootViewController = vc;
  [self.window makeKeyAndVisible];
  [self checkDylib];
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(4 * NSEC_PER_SEC)),
                 dispatch_get_main_queue(), ^{
                   [self appendLog];
                   [self pollConsole];
                 });
  return YES;
}

- (void)append:(NSString *)line {
  NSLog(@"U1SIM: %@", line);
  dispatch_async(dispatch_get_main_queue(), ^{
    self.textView.text = [self.textView.text stringByAppendingString:[line stringByAppendingString:@"\n"]];
  });
}

- (NSString *)documentsLog {
  NSArray<NSString *> *paths =
      NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
  NSString *docs = paths.firstObject ?: NSTemporaryDirectory();
  NSString *logPath = [docs stringByAppendingPathComponent:@"unitedone.log"];
  NSString *text = [NSString stringWithContentsOfFile:logPath encoding:NSUTF8StringEncoding error:nil];
  return text ?: [NSString stringWithFormat:@"(no log at %@)", logPath];
}

- (void)appendLog {
  [self append:[NSString stringWithFormat:@"dylib bootstrap log:\n%@", [self documentsLog]]];
}

- (void)checkDylib {
  int (*apiVersion)(void) = (int (*)(void))dlsym(RTLD_DEFAULT, "u1_api_version");
  if (!apiVersion) {
    [self append:@"dylib: u1_api_version symbol NOT found"];
    return;
  }
  [self append:[NSString stringWithFormat:@"dylib: libUnitedOne.dylib loaded, u1_api_version() = %d",
                                           apiVersion()]];
}

- (void)pollConsole {
  self.attempts += 1;
  const int attempt = self.attempts;
  NSURL *statusURL = [NSURL URLWithString:@"http://127.0.0.1:38470/status"];
  [[[NSURLSession sharedSession]
      dataTaskWithURL:statusURL
    completionHandler:^(NSData *data, NSURLResponse *resp, NSError *err) {
      if (err) {
        [self append:[NSString stringWithFormat:@"attempt %d: GET /status ERROR: %@", attempt,
                                                err.localizedDescription]];
        if (attempt < 12) {
          dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(2 * NSEC_PER_SEC)),
                         dispatch_get_main_queue(), ^{ [self pollConsole]; });
        } else {
          [self appendLog];
          [self append:@"RESULT: console NOT reachable in iOS Simulator"];
        }
        return;
      }
      NSString *body = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
      [self append:[NSString stringWithFormat:@"GET /status HTTP %ld:\n%@",
                                              (long)((NSHTTPURLResponse *)resp).statusCode, body]];
      NSURL *rootURL = [NSURL URLWithString:@"http://127.0.0.1:38470/"];
      [[[NSURLSession sharedSession]
          dataTaskWithURL:rootURL
        completionHandler:^(NSData *data2, NSURLResponse *resp2, NSError *err2) {
          if (err2) {
            [self append:[NSString stringWithFormat:@"GET / ERROR: %@", err2.localizedDescription]];
            return;
          }
          NSString *html = [[NSString alloc] initWithData:data2 encoding:NSUTF8StringEncoding];
          BOOL hasTitle = [html containsString:@"UnitedOne Mobile Test Console"];
          [self append:[NSString stringWithFormat:@"GET / -> %lu bytes, console title found: %@",
                                                  (unsigned long)html.length,
                                                  hasTitle ? @"YES" : @"NO"]];
          [self append:@"RESULT: dylib loaded + console reachable in iOS Simulator"];
        }] resume];
    }] resume];
}

@end

int main(int argc, char *argv[]) {
  @autoreleasepool {
    return UIApplicationMain(argc, argv, nil, NSStringFromClass([AppDelegate class]));
  }
}
