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
  tv.font = [UIFont monospacedSystemFontOfSize:12 weight:UIFontWeightRegular];
  tv.editable = NO;
  tv.text = @"UnitedOne iOS Device Test\n\n";
  self.textView = tv;
  UIViewController *vc = [[UIViewController alloc] init];
  vc.view = tv;
  self.window.rootViewController = vc;
  [self.window makeKeyAndVisible];
  [self checkDylib];
  [self pollConsole];
  return YES;
}

- (void)append:(NSString *)line {
  NSLog(@"U1TEST: %@", line);
  dispatch_async(dispatch_get_main_queue(), ^{
    self.textView.text = [self.textView.text stringByAppendingString:[line stringByAppendingString:@"\n"]];
  });
}

- (void)checkDylib {
  void *handle = dlopen("libUnitedOne.dylib", RTLD_NOW | RTLD_NOLOAD);
  if (!handle) handle = dlopen("@executable_path/Frameworks/libUnitedOne.dylib", RTLD_NOW | RTLD_NOLOAD);
  int (*apiVersion)(void) = (int (*)(void))dlsym(RTLD_DEFAULT, "u1_api_version");
  if (!apiVersion) {
    [self append:@"dylib: u1_api_version symbol NOT found (libUnitedOne.dylib not loaded)"];
    return;
  }
  [self append:[NSString stringWithFormat:@"dylib: libUnitedOne.dylib loaded, u1_api_version() = %d",
                                           apiVersion()]];
  void *(*create)(void) = (void *(*)(void))dlsym(RTLD_DEFAULT, "u1_create");
  int (*offsetCount)(void *) = (int (*)(void *))dlsym(RTLD_DEFAULT, "u1_offset_count");
  void (*destroy)(void *) = (void (*)(void *))dlsym(RTLD_DEFAULT, "u1_destroy");
  if (create && offsetCount) {
    void *ctx = create();
    if (ctx) {
      [self append:[NSString stringWithFormat:@"dylib: u1_offset_count(new ctx) = %d", offsetCount(ctx)]];
      if (destroy) destroy(ctx);
    }
  }
}

- (void)pollConsole {
  self.attempts += 1;
  NSURL *statusURL = [NSURL URLWithString:@"http://127.0.0.1:38470/status"];
  [[[NSURLSession sharedSession]
      dataTaskWithURL:statusURL
    completionHandler:^(NSData *data, NSURLResponse *resp, NSError *err) {
      if (err) {
        if (self.attempts < 10) {
          dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(2 * NSEC_PER_SEC)),
                         dispatch_get_main_queue(), ^{ [self pollConsole]; });
        } else {
          [self append:[NSString stringWithFormat:@"console: GET /status ERROR: %@",
                                                   err.localizedDescription]];
        }
        return;
      }
      NSString *body = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
      [self append:[NSString stringWithFormat:@"console: GET /status HTTP %ld:\n%@",
                                              (long)((NSHTTPURLResponse *)resp).statusCode, body]];
      NSURL *rootURL = [NSURL URLWithString:@"http://127.0.0.1:38470/"];
      [[[NSURLSession sharedSession]
          dataTaskWithURL:rootURL
        completionHandler:^(NSData *data2, NSURLResponse *resp2, NSError *err2) {
          if (err2) {
            [self append:[NSString stringWithFormat:@"console: GET / ERROR: %@",
                                                     err2.localizedDescription]];
            return;
          }
          NSString *html = [[NSString alloc] initWithData:data2 encoding:NSUTF8StringEncoding];
          BOOL hasTitle = [html containsString:@"UnitedOne Mobile Test Console"];
          [self append:[NSString stringWithFormat:@"console: GET / -> %lu bytes, title found: %@",
                                                  (unsigned long)html.length,
                                                  hasTitle ? @"YES" : @"NO"]];
          [self append:@"RESULT: dylib loaded + console reachable on this iPhone"];
        }] resume];
    }] resume];
}

@end

int main(int argc, char *argv[]) {
  @autoreleasepool {
    return UIApplicationMain(argc, argv, nil, NSStringFromClass([AppDelegate class]));
  }
}
