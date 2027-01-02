#import <UIKit/UIKit.h>

#include <cstring>
#include <string>
#include <vector>

#include "unitedone/c_api.h"

#ifndef U1_BUILD_ID
#define U1_BUILD_ID "dev"
#endif

extern "C" u1_context *u1_ios_bootstrap_context(void);
extern "C" void u1_ios_log_line(const char *text);

namespace {

// In-app update check: version.json lives next to the IPA on the install page
// and carries the build id of the published dylib. When it differs from the id
// compiled into this build, the Home tab offers an in-place update (the
// itms-services manifest installs the new IPA over this app; files in
// Documents/UnitedOne stay).
const char *kUpdateVersionUrl =
    "https://jonesbeltner-create.github.io/Executor-Test/version.json";
const char *kUpdateManifestUrl =
    "https://jonesbeltner-create.github.io/Executor-Test/manifest.plist";

UIColor *u1Color(uint32_t hex, CGFloat alpha) {
  return [UIColor colorWithRed:((hex >> 16) & 0xFF) / 255.0
                         green:((hex >> 8) & 0xFF) / 255.0
                          blue:(hex & 0xFF) / 255.0
                         alpha:alpha];
}

const uint32_t kBg = 0x0E1015;
const uint32_t kCard = 0x171B24;
const uint32_t kCardAlt = 0x1D2230;
const uint32_t kStroke = 0x2A3040;
const uint32_t kAccent = 0x5B7CFA;
const uint32_t kText = 0xF2F4F8;
const uint32_t kSub = 0x8B93A7;
const uint32_t kGreen = 0x3DDC84;
const uint32_t kAmber = 0xFFB020;
const uint32_t kRed = 0xFF5C5C;

UILabel *u1Label(NSString *text, UIFont *font, UIColor *color) {
  UILabel *label = [[UILabel alloc] init];
  label.text = text;
  label.font = font;
  label.textColor = color;
  label.backgroundColor = UIColor.clearColor;
  label.numberOfLines = 1;
  return label;
}

UIButton *u1Button(NSString *title, UIColor *background, UIColor *foreground, UIFont *font) {
  UIButton *button = [UIButton buttonWithType:UIButtonTypeCustom];
  [button setTitle:title forState:UIControlStateNormal];
  [button setTitleColor:foreground forState:UIControlStateNormal];
  button.titleLabel.font = font;
  button.backgroundColor = background;
  button.layer.cornerRadius = 10;
  button.layer.cornerCurve = kCACornerCurveContinuous;
  return button;
}

UIView *u1Card(void) {
  UIView *view = [[UIView alloc] init];
  view.backgroundColor = u1Color(kCard, 1.0);
  view.layer.cornerRadius = 14;
  view.layer.cornerCurve = kCACornerCurveContinuous;
  view.layer.borderWidth = 1.0 / UIScreen.mainScreen.scale;
  view.layer.borderColor = u1Color(kStroke, 0.8).CGColor;
  return view;
}

NSString *u1Documents(void) {
  NSArray<NSString *> *paths =
      NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
  return paths.firstObject ?: NSTemporaryDirectory();
}

NSString *u1ConsoleLogPath(void) {
  NSString *dir = [u1Documents() stringByAppendingPathComponent:@"UnitedOne"];
  [[NSFileManager defaultManager] createDirectoryAtPath:dir
                            withIntermediateDirectories:YES
                                             attributes:nil
                                                  error:nil];
  return [dir stringByAppendingPathComponent:@"console.log"];
}

NSString *u1WorkspacePath(void) {
  NSString *dir = [[u1Documents() stringByAppendingPathComponent:@"UnitedOne"]
      stringByAppendingPathComponent:@"workspace"];
  [[NSFileManager defaultManager] createDirectoryAtPath:dir
                            withIntermediateDirectories:YES
                                             attributes:nil
                                                  error:nil];
  return dir;
}

u1_context *u1Ctx(void) { return u1_ios_bootstrap_context(); }

void u1Log(NSString *text) {
  NSString *line = [NSString stringWithFormat:@"[ui] %@\n", text ?: @""];
  u1_ios_log_line(line.UTF8String);
}

NSString *u1TailOfConsole(NSUInteger maxChars) {
  NSData *data = [NSData dataWithContentsOfFile:u1ConsoleLogPath()];
  if (!data) return @"";
  NSString *text = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
  if (!text) return @"";
  if (text.length <= maxChars) return text;
  return [text substringFromIndex:text.length - maxChars];
}

NSString *u1LastError(u1_context *ctx, NSString *fallback) {
  const char *message = ctx ? u1_last_error(ctx) : nullptr;
  if (message && *message) return [NSString stringWithUTF8String:message];
  return fallback;
}

dispatch_queue_t u1ExecuteQueue(void) {
  static dispatch_queue_t queue;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    queue = dispatch_queue_create("unitedone.execute", DISPATCH_QUEUE_SERIAL);
  });
  return queue;
}

// Routes Lua `print` into the executor console (rconsoleprint) the first time a
// script runs, so the Console tab shows what scripts print.
const char *kPrintPreamble =
    "if not _G.__u1_print then\n"
    "  local original\n"
    "  local ok, res = pcall(hookfunction, print, function(...)\n"
    "    local n = select('#', ...)\n"
    "    local parts = {}\n"
    "    for i = 1, n do\n"
    "      local good, s = pcall(tostring, select(i, ...))\n"
    "      parts[i] = good and s or '?'\n"
    "    end\n"
    "    pcall(rconsoleprint, table.concat(parts, string.char(9)))\n"
    "    if original then return original(...) end\n"
    "  end)\n"
    "  if ok then\n"
    "    original = res\n"
    "    _G.__u1_print = true\n"
    "  else\n"
    "    rconsoleprint('[ui] print hook unavailable: ' .. tostring(res))\n"
    "  end\n"
    "end\n";

// Runs once per app session before the first script: prints what the executor
// thread can see and whether a spawned thread resumes after task.wait, so a
// script that "finishes" without running anything leaves a trace in the
// console.
const char *kSelfTestSource =
    "local function out(s) pcall(rconsoleprint, '[u1] selftest ' .. s) end\n"
    "out('start id=' .. tostring(select(2, pcall(getthreadidentity))) .. ' caller=' .. "
    "tostring(select(2, pcall(checkcaller))))\n"
    "local okg, gerr = pcall(function() return #game:GetService('Players'):GetChildren() end)\n"
    "out('game=' .. tostring(okg) .. (okg and '' or (' ' .. tostring(gerr))))\n"
    "local okc, cerr = pcall(function()\n"
    "  local s = Instance.new('ScreenGui')\n"
    "  s.Parent = game:GetService('CoreGui')\n"
    "  s:Destroy()\n"
    "end)\n"
    "out('coregui=' .. tostring(okc) .. (okc and '' or (' ' .. tostring(cerr))))\n"
    "local oks, serr = pcall(function() task.spawn(function() out('child ran') end) end)\n"
    "out('spawn=' .. tostring(oks) .. (oks and '' or (' ' .. tostring(serr))))\n"
    "local t0 = os.clock()\n"
    "local okw, werr = pcall(function() task.wait(0.1) end)\n"
    "out(string.format('wait=%s elapsed=%.3f %s', tostring(okw), os.clock() - t0, okw and '' or "
    "tostring(werr)))\n"
    "out('done')\n";

// Runs `source` on a serial background queue (the VM dispatch layer hops to the
// game's script thread) and calls back on the main queue with (ok, message).
void u1ExecuteAsync(NSString *source, NSString *chunk, void (^done)(BOOL ok, NSString *message)) {
  NSString *code = [source copy];
  NSString *name = [chunk copy];
  dispatch_async(u1ExecuteQueue(), ^{
    u1_context *ctx = u1Ctx();
    int placeOk = 0;
    const int64_t place = (ctx && u1_is_attached(ctx)) ? u1_place_id(ctx, &placeOk) : 0;
    if (!ctx || !u1_is_attached(ctx) || !placeOk || place <= 0) {
      dispatch_async(dispatch_get_main_queue(), ^{
        if (done) done(NO, @"Join a game first — scripts run inside a game, not on the Roblox home screen.");
      });
      return;
    }
    static BOOL printWrapped = NO;
    if (!printWrapped) {
      std::vector<char> ignored(256, '\0');
      if (u1_execute(ctx, kPrintPreamble, "=unitedone_print", ignored.data(),
                     static_cast<int>(ignored.size())) == 0) {
        printWrapped = YES;
      }
    }
    static BOOL selfTested = NO;
    if (!selfTested) {
      std::vector<char> selfOut(256, '\0');
      if (u1_execute(ctx, kSelfTestSource, "=unitedone_selftest", selfOut.data(),
                     static_cast<int>(selfOut.size())) == 0) {
        selfTested = YES;
      }
    }
    std::vector<char> message(4096, '\0');
    const int rc = u1_execute(ctx, code.UTF8String, name.UTF8String, message.data(),
                              static_cast<int>(message.size()));
    NSString *text = message[0] ? [NSString stringWithUTF8String:message.data()] : @"";
    if (rc != 0 && text.length == 0) text = u1LastError(ctx, @"execution failed");
    dispatch_async(dispatch_get_main_queue(), ^{
      if (done) done(rc == 0, text ?: @"");
    });
  });
}

BOOL u1AttachNow(NSString *__strong *errorOut) {
  u1_context *ctx = u1Ctx();
  if (!ctx) {
    if (errorOut) *errorOut = @"executor context is not ready";
    return NO;
  }
  if (u1_is_attached(ctx)) return YES;
  const int rc = u1_attach_self(ctx);
  if (rc != 0) {
    if (errorOut) *errorOut = u1LastError(ctx, @"attach failed");
    return NO;
  }
  const int opcodes = u1_opcode_map_load(ctx);
  if (opcodes != 0) {
    if (errorOut) *errorOut = u1LastError(ctx, @"opcode tables unavailable");
    return NO;
  }
  return YES;
}

}  // namespace

// ---------------------------------------------------------------------------
// Floating button
// ---------------------------------------------------------------------------

@interface U1FloatingButton : UIButton
@property(nonatomic, strong) UIView *updateDot;
- (void)setUpdateAvailable:(BOOL)available;
@end

@implementation U1FloatingButton
- (instancetype)initWithFrame:(CGRect)frame {
  self = [super initWithFrame:frame];
  if (!self) return nil;
  self.layer.cornerRadius = frame.size.width / 2.0;
  self.layer.cornerCurve = kCACornerCurveContinuous;
  self.layer.shadowColor = UIColor.blackColor.CGColor;
  self.layer.shadowOpacity = 0.45f;
  self.layer.shadowRadius = 10.0f;
  self.layer.shadowOffset = CGSizeMake(0, 4);
  self.backgroundColor = u1Color(0x12151D, 0.96);
  self.layer.borderWidth = 2.0;
  self.layer.borderColor = u1Color(kAccent, 0.9).CGColor;
  UILabel *text = u1Label(@"U1", [UIFont systemFontOfSize:18 weight:UIFontWeightHeavy], u1Color(kText, 1));
  text.textAlignment = NSTextAlignmentCenter;
  text.frame = self.bounds;
  text.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
  text.userInteractionEnabled = NO;
  [self addSubview:text];
  self.updateDot = [[UIView alloc] initWithFrame:CGRectMake(frame.size.width - 14, 2, 12, 12)];
  self.updateDot.backgroundColor = u1Color(kGreen, 1);
  self.updateDot.layer.cornerRadius = 6;
  self.updateDot.layer.borderWidth = 2;
  self.updateDot.layer.borderColor = u1Color(0x12151D, 1).CGColor;
  self.updateDot.userInteractionEnabled = NO;
  self.updateDot.hidden = YES;
  [self addSubview:self.updateDot];
  return self;
}

- (void)setUpdateAvailable:(BOOL)available {
  self.updateDot.hidden = !available;
  self.layer.borderColor = (available ? u1Color(kGreen, 0.95) : u1Color(kAccent, 0.9)).CGColor;
}
- (void)setHighlighted:(BOOL)highlighted {
  [super setHighlighted:highlighted];
  self.alpha = highlighted ? 0.7 : 1.0;
}
@end

// ---------------------------------------------------------------------------
// Script editor (name field + code text view)
// ---------------------------------------------------------------------------

@class U1Panel;

@interface U1EditorView : UIView <UITextViewDelegate>
@property(nonatomic, copy) void (^onCancel)(void);
@property(nonatomic, copy) void (^onSave)(NSString *name, NSString *code, BOOL run);
@property(nonatomic, strong) UITextField *nameField;
@property(nonatomic, strong) UITextView *codeView;
@property(nonatomic, strong) UIButton *runButton;
@property(nonatomic, strong) UIButton *saveButton;
@property(nonatomic, strong) UIButton *backButton;
@property(nonatomic, strong) UILabel *hint;
@property(nonatomic, assign) CGFloat keyboardInset;
- (void)loadName:(NSString *)name code:(NSString *)code isNew:(BOOL)isNew;
@end

@implementation U1EditorView

- (instancetype)initWithFrame:(CGRect)frame {
  self = [super initWithFrame:frame];
  if (!self) return nil;
  self.backgroundColor = u1Color(kBg, 1.0);
  self.layer.cornerRadius = 22;
  self.layer.cornerCurve = kCACornerCurveContinuous;
  self.clipsToBounds = YES;

  UIToolbar *accessory = [[UIToolbar alloc] initWithFrame:CGRectMake(0, 0, 320, 44)];
  accessory.barStyle = UIBarStyleBlack;
  accessory.items = @[
    [[UIBarButtonItem alloc] initWithBarButtonSystemItem:UIBarButtonSystemItemFlexibleSpace
                                                  target:nil
                                                  action:nil],
    [[UIBarButtonItem alloc] initWithTitle:@"Done"
                                     style:UIBarButtonItemStyleDone
                                    target:self
                                    action:@selector(dismissKeyboard)]
  ];

  UILabel *title = u1Label(@"Script", [UIFont systemFontOfSize:16 weight:UIFontWeightBold], u1Color(kText, 1));
  title.frame = CGRectMake(14, 10, 200, 22);
  title.autoresizingMask = UIViewAutoresizingFlexibleWidth;
  [self addSubview:title];

  self.nameField = [[UITextField alloc] initWithFrame:CGRectMake(14, 38, frame.size.width - 28, 34)];
  self.nameField.autoresizingMask = UIViewAutoresizingFlexibleWidth;
  self.nameField.backgroundColor = u1Color(kCard, 1.0);
  self.nameField.textColor = u1Color(kText, 1);
  self.nameField.font = [UIFont monospacedSystemFontOfSize:13 weight:UIFontWeightRegular];
  self.nameField.layer.cornerRadius = 8;
  self.nameField.layer.borderWidth = 1.0 / UIScreen.mainScreen.scale;
  self.nameField.layer.borderColor = u1Color(kStroke, 1).CGColor;
  self.nameField.leftView = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 10, 10)];
  self.nameField.leftViewMode = UITextFieldViewModeAlways;
  self.nameField.autocapitalizationType = UITextAutocapitalizationTypeNone;
  self.nameField.autocorrectionType = UITextAutocorrectionTypeNo;
  self.nameField.placeholder = @"name.lua";
  self.nameField.inputAccessoryView = accessory;
  self.nameField.attributedPlaceholder =
      [[NSAttributedString alloc] initWithString:@"name.lua"
                                      attributes:@{NSForegroundColorAttributeName : u1Color(kSub, 0.8)}];
  [self addSubview:self.nameField];

  self.codeView = [[UITextView alloc] initWithFrame:CGRectZero];
  self.codeView.backgroundColor = u1Color(kCard, 1.0);
  self.codeView.textColor = u1Color(kText, 1);
  self.codeView.font = [UIFont monospacedSystemFontOfSize:12 weight:UIFontWeightRegular];
  self.codeView.layer.cornerRadius = 10;
  self.codeView.layer.borderWidth = 1.0 / UIScreen.mainScreen.scale;
  self.codeView.layer.borderColor = u1Color(kStroke, 1).CGColor;
  self.codeView.autocapitalizationType = UITextAutocapitalizationTypeNone;
  self.codeView.autocorrectionType = UITextAutocorrectionTypeNo;
  self.codeView.smartQuotesType = UITextSmartQuotesTypeNo;
  self.codeView.smartDashesType = UITextSmartDashesTypeNo;
  self.codeView.keyboardAppearance = UIKeyboardAppearanceDark;
  self.codeView.textContainerInset = UIEdgeInsetsMake(8, 6, 8, 6);
  self.codeView.delegate = self;
  self.codeView.inputAccessoryView = accessory;
  [self addSubview:self.codeView];

  self.saveButton = u1Button(@"Save", u1Color(kCardAlt, 1), u1Color(kText, 1),
                             [UIFont systemFontOfSize:14 weight:UIFontWeightSemibold]);
  [self.saveButton addTarget:self action:@selector(saveTapped) forControlEvents:UIControlEventTouchUpInside];
  [self addSubview:self.saveButton];

  self.runButton = u1Button(@"Save & Run", u1Color(kAccent, 1), UIColor.whiteColor,
                             [UIFont systemFontOfSize:14 weight:UIFontWeightSemibold]);
  [self.runButton addTarget:self action:@selector(runTapped) forControlEvents:UIControlEventTouchUpInside];
  [self addSubview:self.runButton];

  self.backButton = u1Button(@"‹ Back", u1Color(kCard, 1), u1Color(kText, 1),
                             [UIFont systemFontOfSize:13 weight:UIFontWeightSemibold]);
  self.backButton.layer.cornerRadius = 8;
  [self.backButton addTarget:self
                      action:@selector(cancelTapped)
            forControlEvents:UIControlEventTouchUpInside];
  [self addSubview:self.backButton];
  title.hidden = YES;

  self.hint = u1Label(@"", [UIFont systemFontOfSize:11 weight:UIFontWeightRegular], u1Color(kSub, 1));
  self.hint.numberOfLines = 1;
  self.hint.adjustsFontSizeToFitWidth = YES;
  self.hint.minimumScaleFactor = 0.8;
  [self addSubview:self.hint];

  [[NSNotificationCenter defaultCenter] addObserver:self
                                           selector:@selector(keyboardWillChange:)
                                               name:UIKeyboardWillChangeFrameNotification
                                             object:nil];
  return self;
}

- (void)dismissKeyboard {
  [self endEditing:YES];
}

- (void)keyboardWillChange:(NSNotification *)note {
  if (self.hidden || self.window == nil) return;
  const CGRect keyboard = [note.userInfo[UIKeyboardFrameEndUserInfoKey] CGRectValue];
  const CGRect windowRect = [self convertRect:self.bounds toView:nil];
  const CGFloat overlap = MAX(0.0, (windowRect.origin.y + windowRect.size.height) - keyboard.origin.y);
  const CGFloat inset = (overlap > 1.0) ? (overlap + 6.0) : 0.0;
  if (fabs(inset - self.keyboardInset) < 0.5) return;
  self.keyboardInset = inset;
  [self setNeedsLayout];
}

- (void)layoutSubviews {
  [super layoutSubviews];
  const CGFloat width = self.bounds.size.width;
  const CGFloat usable = MAX(140.0, self.bounds.size.height - self.keyboardInset);
  const CGFloat pad = 12;
  self.backButton.frame = CGRectMake(pad, 8, 62, 26);
  self.hint.frame = CGRectMake(pad + 70, 8, MAX(40.0, width - pad * 2 - 70), 26);
  self.nameField.frame = CGRectMake(pad, 42, width - pad * 2, 32);
  const CGFloat buttonY = usable - 40;
  self.saveButton.frame = CGRectMake(pad, buttonY, 82, 32);
  self.runButton.frame = CGRectMake(pad + 90, buttonY, MAX(60.0, width - pad * 2 - 90), 32);
  self.codeView.frame = CGRectMake(pad, 80, width - pad * 2, MAX(44.0, buttonY - 80 - 6));
}

- (void)dealloc {
  [[NSNotificationCenter defaultCenter] removeObserver:self];
}

- (void)loadName:(NSString *)name code:(NSString *)code isNew:(BOOL)isNew {
  self.nameField.text = name ?: @"";
  self.codeView.text = code ?: @"";
  self.hint.text = isNew ? @"Write a script, then Save & Run." : @"Edit the script, then Save & Run.";
}

- (NSString *)normalizedName {
  NSString *name = [self.nameField.text
      stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
  if (name.length == 0) name = @"script";
  if (![name.lowercaseString hasSuffix:@".lua"] && ![name.lowercaseString hasSuffix:@".txt"]) {
    name = [name stringByAppendingString:@".lua"];
  }
  NSCharacterSet *bad = [NSCharacterSet characterSetWithCharactersInString:@"/\\:"];
  name = [[name componentsSeparatedByCharactersInSet:bad] componentsJoinedByString:@"_"];
  return name;
}

- (void)saveTapped {
  if (self.onSave) self.onSave([self normalizedName], self.codeView.text ?: @"", NO);
}
- (void)runTapped {
  if (self.onSave) self.onSave([self normalizedName], self.codeView.text ?: @"", YES);
}
- (void)cancelTapped {
  [self endEditing:YES];
  if (self.onCancel) self.onCancel();
}
@end

// ---------------------------------------------------------------------------
// Script hub (ScriptBlox + RScripts)
// ---------------------------------------------------------------------------

@interface U1HubItem : NSObject
@property(nonatomic, copy) NSString *title;
@property(nonatomic, copy) NSString *gameName;
@property(nonatomic, copy) NSString *provider;
@property(nonatomic, copy) NSString *loader;
@property(nonatomic, assign) NSInteger views;
@property(nonatomic, assign) BOOL hasKey;
@property(nonatomic, assign) BOOL patched;
@property(nonatomic, assign) BOOL verified;
@end

@implementation U1HubItem
@end

NSString *u1StringValue(id value) {
  return [value isKindOfClass:[NSString class]] ? value : nil;
}

NSInteger u1IntValue(id value) {
  if ([value isKindOfClass:[NSNumber class]]) return [value integerValue];
  if ([value isKindOfClass:[NSString class]]) return [value integerValue];
  return 0;
}

BOOL u1BoolValue(id value) {
  if ([value isKindOfClass:[NSNumber class]]) return [value boolValue];
  if ([value isKindOfClass:[NSString class]]) return [value boolValue];
  return NO;
}

NSString *u1FormatViews(NSInteger views) {
  if (views >= 1000000) return [NSString stringWithFormat:@"%.1fM", views / 1000000.0];
  if (views >= 1000) return [NSString stringWithFormat:@"%.1fK", views / 1000.0];
  return [NSString stringWithFormat:@"%ld", (long)views];
}

NSString *u1LoaderForURL(NSString *url) {
  if (url.length == 0) return @"";
  const char quote = '"';
  return [NSString stringWithFormat:@"loadstring(game:HttpGet(%c%@%c))()", quote, url, quote];
}

NSArray<U1HubItem *> *u1ParseScriptBlox(NSData *data) {
  NSMutableArray<U1HubItem *> *items = [NSMutableArray array];
  id root = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
  if (![root isKindOfClass:[NSDictionary class]]) return items;
  id result = root[@"result"];
  if (![result isKindOfClass:[NSDictionary class]]) return items;
  id scripts = result[@"scripts"];
  if (![scripts isKindOfClass:[NSArray class]]) return items;
  for (id entry in scripts) {
    if (![entry isKindOfClass:[NSDictionary class]]) continue;
    NSDictionary *script = entry;
    U1HubItem *item = [[U1HubItem alloc] init];
    item.title = u1StringValue(script[@"title"]) ?: @"Untitled";
    id game = script[@"game"];
    if ([game isKindOfClass:[NSDictionary class]]) item.gameName = u1StringValue(game[@"name"]) ?: @"";
    item.provider = @"ScriptBlox";
    item.views = u1IntValue(script[@"views"]);
    item.hasKey = u1BoolValue(script[@"key"]);
    item.patched = u1BoolValue(script[@"isPatched"]);
    item.verified = u1BoolValue(script[@"verified"]);
    NSString *loader = u1StringValue(script[@"script"]);
    NSString *slug = u1StringValue(script[@"slug"]);
    if (loader.length == 0 && slug.length > 0) {
      loader = u1LoaderForURL([@"https://scriptblox.com/raw/" stringByAppendingString:slug]);
    }
    item.loader = loader ?: @"";
    if (item.loader.length > 0) [items addObject:item];
  }
  return items;
}

NSArray<U1HubItem *> *u1ParseRScripts(NSData *data) {
  NSMutableArray<U1HubItem *> *items = [NSMutableArray array];
  id root = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
  if (![root isKindOfClass:[NSDictionary class]]) return items;
  id scripts = root[@"scripts"];
  if (![scripts isKindOfClass:[NSArray class]]) return items;
  for (id entry in scripts) {
    if (![entry isKindOfClass:[NSDictionary class]]) continue;
    NSDictionary *script = entry;
    U1HubItem *item = [[U1HubItem alloc] init];
    item.title = u1StringValue(script[@"title"]) ?: @"Untitled";
    item.provider = @"RScripts";
    item.views = u1IntValue(script[@"views"]);
    item.hasKey = u1BoolValue(script[@"keySystem"]);
    id game = script[@"game"];
    if ([game isKindOfClass:[NSDictionary class]]) {
      NSString *name = u1StringValue(game[@"name"]);
      NSString *link = u1StringValue(game[@"gameLink"]);
      if (name.length == 0 && link.length > 0) {
        name = [[link lastPathComponent] stringByReplacingOccurrencesOfString:@"-" withString:@" "];
      }
      item.gameName = name ?: @"";
    }
    NSString *raw = u1StringValue(script[@"rawScript"]);
    item.loader = u1LoaderForURL(raw);
    if (item.loader.length > 0) [items addObject:item];
  }
  return items;
}

// Fetches one page from the selected provider. Completion runs on the main queue.
void u1HubFetch(NSString *provider, NSString *query, NSInteger page,
                void (^completion)(NSArray<U1HubItem *> *items, NSString *error)) {
  NSString *encoded = [query stringByAddingPercentEncodingWithAllowedCharacters:
                                 [NSCharacterSet URLQueryAllowedCharacterSet]] ?: @"";
  NSString *urlString = nil;
  if ([provider isEqualToString:@"RScripts"]) {
    if (query.length > 0) {
      urlString = [NSString stringWithFormat:
          @"https://rscripts.net/api/v2/scripts?page=%ld&orderBy=views&sort=desc&search=%@",
          (long)page, encoded];
    } else {
      urlString = [NSString stringWithFormat:
          @"https://rscripts.net/api/v2/scripts?page=%ld&orderBy=views&sort=desc", (long)page];
    }
  } else {
    if (query.length > 0) {
      urlString = [NSString stringWithFormat:
          @"https://scriptblox.com/api/script/search?q=%@&page=%ld&max=20", encoded, (long)page];
    } else {
      urlString = [NSString stringWithFormat:@"https://scriptblox.com/api/script/trending?page=%ld",
                                                 (long)page];
    }
  }
  NSURL *url = [NSURL URLWithString:urlString];
  if (!url) {
    completion(@[], @"bad url");
    return;
  }
  NSMutableURLRequest *request = [NSMutableURLRequest requestWithURL:url];
  request.timeoutInterval = 20;
  [request setValue:@"Mozilla/5.0 (iPhone; CPU iPhone OS 18_0 like Mac OS X) AppleWebKit/605.1.15"
      forHTTPHeaderField:@"User-Agent"];
  [request setValue:@"application/json" forHTTPHeaderField:@"Accept"];
  NSURLSessionDataTask *task = [[NSURLSession sharedSession]
      dataTaskWithRequest:request
        completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
          NSArray<U1HubItem *> *items = @[];
          NSString *message = nil;
          if (error) {
            message = error.localizedDescription ?: @"network error";
          } else if (!data) {
            message = @"empty response";
          } else {
            const NSInteger status = [response isKindOfClass:[NSHTTPURLResponse class]]
                                         ? ((NSHTTPURLResponse *)response).statusCode
                                         : 0;
            if (status >= 400) {
              message = [NSString stringWithFormat:@"HTTP %ld", (long)status];
            } else {
              items = [provider isEqualToString:@"RScripts"] ? u1ParseRScripts(data)
                                                              : u1ParseScriptBlox(data);
            }
          }
          dispatch_async(dispatch_get_main_queue(), ^{
            completion(items, message);
          });
        }];
  [task resume];
}

// ---------------------------------------------------------------------------
// Panel
// ---------------------------------------------------------------------------

@interface U1Panel : UIView
@property(nonatomic, copy) void (^onClose)(void);
@property(nonatomic, strong) UILabel *statusDot;
@property(nonatomic, strong) UILabel *statusText;
@property(nonatomic, strong) UILabel *subtitle;
@property(nonatomic, strong) NSMutableArray<UIButton *> *tabButtons;
@property(nonatomic, strong) NSMutableArray<UIView *> *tabViews;
@property(nonatomic, strong) UIView *content;
@property(nonatomic, strong) UIView *tabBar;
@property(nonatomic, strong) UIButton *closeButton;
@property(nonatomic, assign) NSInteger activeTab;
// Home
@property(nonatomic, strong) UILabel *executorValue;
@property(nonatomic, strong) UILabel *placeValue;
@property(nonatomic, strong) UILabel *identityValue;
@property(nonatomic, strong) UILabel *offsetsValue;
@property(nonatomic, strong) UIButton *updateButton;
@property(nonatomic, copy) NSString *updateInstallUrl;
// Scripts
@property(nonatomic, strong) UIScrollView *contentScroll;
@property(nonatomic, assign) NSInteger scriptCount;
@property(nonatomic, strong) UIScrollView *scriptScroll;
@property(nonatomic, strong) U1EditorView *editor;
// Console
@property(nonatomic, strong) UITextView *consoleView;
// Hub
@property(nonatomic, strong) UITextField *hubSearch;
@property(nonatomic, strong) UISegmentedControl *hubSource;
@property(nonatomic, strong) UIScrollView *hubScroll;
@property(nonatomic, strong) UILabel *hubStatus;
@property(nonatomic, strong) NSMutableArray<U1HubItem *> *hubItems;
@property(nonatomic, assign) NSInteger hubPage;
@property(nonatomic, assign) BOOL hubLoading;
@property(nonatomic, assign) BOOL hubLoadedOnce;
@property(nonatomic, copy) NSString *hubProvider;
@property(nonatomic, copy) NSString *hubQuery;
// Settings
@property(nonatomic, strong) UISegmentedControl *identityControl;
@property(nonatomic, strong) UISwitch *autoAttachSwitch;
@property(nonatomic, strong) UISwitch *buttonSwitch;
- (void)refreshStatus;
- (void)reloadScripts;
- (void)refreshConsole;
- (void)reloadHub;
- (void)hubFetchPage;
- (void)appendLocalLine:(NSString *)line;
- (void)showTab:(NSInteger)index;
- (void)showUpdate:(NSString *)build installUrl:(NSString *)installUrl;
@end

@implementation U1Panel

- (instancetype)initWithFrame:(CGRect)frame {
  self = [super initWithFrame:frame];
  if (!self) return nil;
  self.backgroundColor = u1Color(kBg, 0.985);
  self.layer.cornerRadius = 22;
  self.layer.cornerCurve = kCACornerCurveContinuous;
  self.layer.borderWidth = 1.0;
  self.layer.borderColor = u1Color(kStroke, 0.9).CGColor;
  self.layer.shadowColor = UIColor.blackColor.CGColor;
  self.layer.shadowOpacity = 0.55f;
  self.layer.shadowRadius = 24;
  self.layer.shadowOffset = CGSizeMake(0, 12);
  self.clipsToBounds = NO;
  self.tabButtons = [NSMutableArray array];
  self.tabViews = [NSMutableArray array];
  self.activeTab = -1;

  // Header
  UILabel *title = u1Label(@"UnitedOne", [UIFont systemFontOfSize:21 weight:UIFontWeightHeavy],
                            u1Color(kText, 1));
  title.frame = CGRectMake(18, 14, 180, 26);
  [self addSubview:title];
  self.subtitle = u1Label(@"iOS · Roblox 2.751.1608", [UIFont systemFontOfSize:11 weight:UIFontWeightMedium],
                           u1Color(kSub, 1));
  self.subtitle.frame = CGRectMake(18, 40, 240, 14);
  [self addSubview:self.subtitle];

  self.statusDot = u1Label(@"●", [UIFont systemFontOfSize:12 weight:UIFontWeightBold], u1Color(kAmber, 1));
  [self addSubview:self.statusDot];
  self.statusText = u1Label(@"waiting", [UIFont systemFontOfSize:11 weight:UIFontWeightSemibold],
                             u1Color(kSub, 1));
  self.statusText.textAlignment = NSTextAlignmentRight;
  [self addSubview:self.statusText];

  self.closeButton = u1Button(@"✕", u1Color(kCard, 1), u1Color(kSub, 1),
                               [UIFont systemFontOfSize:13 weight:UIFontWeightBold]);
  self.closeButton.layer.cornerRadius = 15;
  [self.closeButton addTarget:self
                       action:@selector(closeTapped)
             forControlEvents:UIControlEventTouchUpInside];
  [self addSubview:self.closeButton];

  // Tab bar
  NSArray<NSString *> *titles = @[ @"Home", @"Scripts", @"Hub", @"Console", @"Settings" ];
  self.tabBar = [[UIView alloc] initWithFrame:CGRectZero];
  self.tabBar.backgroundColor = u1Color(kCard, 1.0);
  self.tabBar.layer.cornerRadius = 12;
  self.tabBar.layer.cornerCurve = kCACornerCurveContinuous;
  [self addSubview:self.tabBar];
  for (NSUInteger i = 0; i < titles.count; ++i) {
    UIButton *tab = u1Button(titles[i], UIColor.clearColor, u1Color(kSub, 1),
                             [UIFont systemFontOfSize:12.5 weight:UIFontWeightSemibold]);
    tab.tag = static_cast<NSInteger>(i);
    tab.layer.cornerRadius = 10;
    [tab addTarget:self action:@selector(tabTapped:) forControlEvents:UIControlEventTouchUpInside];
    [self.tabBar addSubview:tab];
    [self.tabButtons addObject:tab];
  }

  // Content container (inside a scroll view so every tab fits in landscape)
  self.contentScroll = [[UIScrollView alloc] initWithFrame:CGRectZero];
  self.contentScroll.showsVerticalScrollIndicator = YES;
  self.contentScroll.alwaysBounceVertical = YES;
  self.contentScroll.delaysContentTouches = NO;
  self.contentScroll.canCancelContentTouches = YES;
  [self addSubview:self.contentScroll];
  self.content = [[UIView alloc] initWithFrame:CGRectZero];
  self.content.backgroundColor = UIColor.clearColor;
  [self.contentScroll addSubview:self.content];

  [self buildHome];
  [self buildScripts];
  [self buildHub];
  [self buildConsole];
  [self buildSettings];
  [self showTab:0];
  return self;
}

- (void)layoutSubviews {
  [super layoutSubviews];
  const CGFloat width = self.bounds.size.width;
  const CGFloat height = self.bounds.size.height;
  self.closeButton.frame = CGRectMake(width - 44, 14, 30, 30);
  self.statusDot.frame = CGRectMake(width - 172, 21, 14, 14);
  self.statusText.frame = CGRectMake(width - 156, 20, 100, 16);
  self.tabBar.frame = CGRectMake(12, 62, width - 24, 36);
  const CGFloat tabWidth = (width - 24) / 5.0;
  for (NSUInteger i = 0; i < self.tabButtons.count; ++i) {
    self.tabButtons[i].frame = CGRectMake(2 + tabWidth * i, 2, tabWidth - 4, 32);
  }
  const CGFloat contentTop = 106;
  const CGFloat visibleHeight = MAX(1.0, height - contentTop);
  self.contentScroll.frame = CGRectMake(0, contentTop, width, visibleHeight);
  const CGFloat contentHeight = MAX(visibleHeight, [self contentHeightForTab:self.activeTab]);
  self.content.frame = CGRectMake(0, 0, width, contentHeight);
  self.contentScroll.contentSize = CGSizeMake(width, contentHeight);
  self.editor.frame = self.bounds;
  if (!self.editor.hidden) [self bringSubviewToFront:self.editor];
  [self layoutHome];
  [self layoutScripts];
  [self layoutHub];
  self.consoleView.frame = CGRectMake(12, 44, width - 24, height - 106 - 44 - 12);
  [self layoutSettings];
}

- (CGFloat)contentHeightForTab:(NSInteger)tab {
  switch (tab) {
    case 0:
      return 416;
    case 1:
      return 56 + MAX(1, self.scriptCount) * 56 + 16;
    case 2:
      return 104 + MAX(1, self.hubItems.count) * 80 + 56;
    case 4:
      return 272;
    default:
      return 0;
  }
}

- (void)closeTapped {
  [self endEditing:YES];
  if (self.onClose) self.onClose();
}

- (void)tabTapped:(UIButton *)sender {
  [self endEditing:YES];
  [self showTab:sender.tag];
}

- (void)showTab:(NSInteger)index {
  if (index < 0 || index >= static_cast<NSInteger>(self.tabViews.count)) return;
  self.activeTab = index;
  for (NSInteger i = 0; i < static_cast<NSInteger>(self.tabViews.count); ++i) {
    self.tabViews[i].hidden = (i != index);
    UIButton *tab = self.tabButtons[i];
    tab.backgroundColor = (i == index) ? u1Color(kAccent, 1) : UIColor.clearColor;
    [tab setTitleColor:(i == index) ? UIColor.whiteColor : u1Color(kSub, 1)
               forState:UIControlStateNormal];
  }
  self.contentScroll.contentOffset = CGPointZero;
  if (index == 1) {
    [self reloadScripts];
  } else if (index == 2) {
    if (!self.hubLoadedOnce) {
      self.hubLoadedOnce = YES;
      self.hubProvider = @"ScriptBlox";
      self.hubQuery = @"";
      self.hubPage = 1;
      self.hubItems = [NSMutableArray array];
      [self hubFetchPage];
    } else {
      [self reloadHub];
    }
  } else if (index == 3) {
    [self refreshConsole];
  }
  [self setNeedsLayout];
  [self refreshStatus];
}

// ----- Home -----

- (void)buildHome {
  UIView *view = [[UIView alloc] initWithFrame:CGRectZero];
  view.backgroundColor = UIColor.clearColor;

  UIView *card = u1Card();
  card.tag = 100;
  [view addSubview:card];
  NSArray<NSString *> *labels = @[ @"Roblox", @"Executor", @"Place", @"Identity", @"Offsets" ];
  NSMutableArray<UILabel *> *values = [NSMutableArray array];
  for (NSUInteger i = 0; i < labels.count; ++i) {
    UILabel *key = u1Label(labels[i], [UIFont systemFontOfSize:13 weight:UIFontWeightMedium],
                           u1Color(kSub, 1));
    key.tag = 200 + static_cast<NSInteger>(i);
    [card addSubview:key];
    UILabel *value = u1Label(@"—", [UIFont systemFontOfSize:13 weight:UIFontWeightSemibold],
                             u1Color(kText, 1));
    value.textAlignment = NSTextAlignmentRight;
    value.tag = 300 + static_cast<NSInteger>(i);
    [card addSubview:value];
    [values addObject:value];
  }
  values[0].text = @"2.751.1608";
  self.executorValue = values[1];
  self.placeValue = values[2];
  self.identityValue = values[3];
  self.offsetsValue = values[4];
  self.executorValue.textColor = u1Color(kAmber, 1);

  UIButton *attach = u1Button(@"Attach now", u1Color(kAccent, 1), UIColor.whiteColor,
                              [UIFont systemFontOfSize:14 weight:UIFontWeightSemibold]);
  attach.tag = 400;
  [attach addTarget:self action:@selector(attachTapped) forControlEvents:UIControlEventTouchUpInside];
  [view addSubview:attach];

  UIButton *clip = u1Button(@"Run from clipboard", u1Color(kCard, 1), u1Color(kText, 1),
                            [UIFont systemFontOfSize:14 weight:UIFontWeightSemibold]);
  clip.tag = 401;
  clip.layer.borderWidth = 1.0 / UIScreen.mainScreen.scale;
  clip.layer.borderColor = u1Color(kStroke, 1).CGColor;
  [clip addTarget:self action:@selector(runClipboardTapped) forControlEvents:UIControlEventTouchUpInside];
  [view addSubview:clip];

  UIButton *console = u1Button(@"Copy console link", u1Color(kCard, 1), u1Color(kText, 1),
                               [UIFont systemFontOfSize:14 weight:UIFontWeightSemibold]);
  console.tag = 402;
  console.layer.borderWidth = 1.0 / UIScreen.mainScreen.scale;
  console.layer.borderColor = u1Color(kStroke, 1).CGColor;
  [console addTarget:self action:@selector(copyConsoleLinkTapped) forControlEvents:UIControlEventTouchUpInside];
  [view addSubview:console];

  UIButton *update = u1Button(@"Update available — tap to install", u1Color(kGreen, 1),
                              u1Color(0x0B1A10, 1),
                              [UIFont systemFontOfSize:14 weight:UIFontWeightSemibold]);
  update.tag = 404;
  update.hidden = YES;
  [update addTarget:self action:@selector(updateTapped) forControlEvents:UIControlEventTouchUpInside];
  [view addSubview:update];
  self.updateButton = update;

  UILabel *foot = u1Label(@"Join any game — UnitedOne attaches automatically.", 
                          [UIFont systemFontOfSize:11.5 weight:UIFontWeightRegular], u1Color(kSub, 1));
  foot.tag = 403;
  foot.numberOfLines = 2;
  [view addSubview:foot];

  self.tabViews[0] = view;
  view.tag = 500;
  [self.content addSubview:view];
}

- (void)layoutHome {
  UIView *view = self.tabViews[0];
  view.frame = self.content.bounds;
  const CGFloat width = view.bounds.size.width;
  UIView *card = [view viewWithTag:100];
  const CGFloat cardY = 8;
  const CGFloat rowHeight = 34;
  const CGFloat rows = 5;
  card.frame = CGRectMake(12, cardY, width - 24, rows * rowHeight + 12);
  for (NSInteger i = 0; i < 5; ++i) {
    UILabel *key = [card viewWithTag:200 + i];
    UILabel *value = [card viewWithTag:300 + i];
    const CGFloat y = 6 + i * rowHeight;
    key.frame = CGRectMake(14, y, 100, rowHeight);
    value.frame = CGRectMake(120, y, card.bounds.size.width - 134, rowHeight);
  }
  UIButton *attach = [view viewWithTag:400];
  UIButton *clip = [view viewWithTag:401];
  UIButton *console = [view viewWithTag:402];
  UILabel *foot = [view viewWithTag:403];
  UIButton *update = [view viewWithTag:404];
  CGFloat y = cardY + card.frame.size.height + 14;
  if (update && !update.hidden) {
    update.frame = CGRectMake(12, y, width - 24, 42);
    y += 52;
  }
  attach.frame = CGRectMake(12, y, width - 24, 42);
  clip.frame = CGRectMake(12, y + 52, width - 24, 42);
  console.frame = CGRectMake(12, y + 104, width - 24, 42);
  foot.frame = CGRectMake(16, y + 156, width - 32, 34);
}

- (void)updateTapped {
  NSString *url = self.updateInstallUrl;
  if (url.length == 0) return;
  NSURL *target = [NSURL URLWithString:url];
  if (!target) return;
  [self appendLocalLine:@"opening the installer for the update…"];
  [UIApplication.sharedApplication openURL:target options:@{} completionHandler:nil];
}

- (void)showUpdate:(NSString *)build installUrl:(NSString *)installUrl {
  if (build.length == 0 || installUrl.length == 0) return;
  self.updateInstallUrl = installUrl;
  [self.updateButton setTitle:[NSString stringWithFormat:@"Update %@ — tap to install", build]
                     forState:UIControlStateNormal];
  if (self.updateButton.hidden) {
    self.updateButton.hidden = NO;
    [self appendLocalLine:[NSString stringWithFormat:@"update available: %@ (installed %s)",
                                                      build, U1_BUILD_ID]];
    [self layoutHome];
  }
}

- (void)attachTapped {
  NSString *error = nil;
  if (u1AttachNow(&error)) {
    [self appendLocalLine:[NSString stringWithFormat:@"build %s", U1_BUILD_ID]];
    [self appendLocalLine:@"attached"];
  } else {
    [self appendLocalLine:[NSString stringWithFormat:@"attach failed: %@", error ?: @"unknown"]];
  }
  [self refreshStatus];
}

- (void)runClipboardTapped {
  NSString *text = UIPasteboard.generalPasteboard.string;
  if (text.length == 0) {
    [self appendLocalLine:@"clipboard is empty"];
    return;
  }
  [self appendLocalLine:[NSString stringWithFormat:@"running clipboard (%lu chars)", (unsigned long)text.length]];
  __weak U1Panel *weakSelf = self;
  u1ExecuteAsync(text, @"=clipboard", ^(BOOL ok, NSString *message) {
    U1Panel *panel = weakSelf;
    if (!panel) return;
    if (ok) {
      [panel appendLocalLine:message.length ? [NSString stringWithFormat:@"clipboard finished: %@", message]
                                            : @"clipboard finished"];
    } else {
      [panel appendLocalLine:[NSString stringWithFormat:@"clipboard error: %@", message]];
    }
  });
}

- (void)copyConsoleLinkTapped {
  UIPasteboard.generalPasteboard.string = @"http://127.0.0.1:38470/";
  [self appendLocalLine:@"copied http://127.0.0.1:38470/ to the clipboard"];
}

- (void)refreshStatus {
  u1_context *ctx = u1Ctx();
  const BOOL attached = ctx && u1_is_attached(ctx) != 0;
  int placeOk = 0;
  const int64_t place = attached ? u1_place_id(ctx, &placeOk) : 0;
  const BOOL inGame = attached && placeOk && place > 0;
  if (inGame) {
    self.executorValue.text = @"Attached";
  } else if (attached) {
    self.executorValue.text = @"Waiting for game";
  } else {
    self.executorValue.text = @"Not attached";
  }
  self.executorValue.textColor = inGame ? u1Color(kGreen, 1) : u1Color(kAmber, 1);
  self.statusDot.textColor = inGame ? u1Color(kGreen, 1) : u1Color(kAmber, 1);
  self.statusText.text = inGame ? @"attached" : @"waiting";
  if (inGame) {
    self.placeValue.text = [NSString stringWithFormat:@"%lld", (long long)place];
    const int identity = u1_get_identity(ctx);
    self.identityValue.text = identity > 0 ? [NSString stringWithFormat:@"%d", identity] : @"—";
  } else {
    self.placeValue.text = @"—";
    self.identityValue.text = @"—";
  }
  const int count = ctx ? u1_offset_count(ctx) : 0;
  self.offsetsValue.text = count > 0 ? [NSString stringWithFormat:@"%d entries", count] : @"missing";
  self.offsetsValue.textColor = count > 0 ? u1Color(kText, 1) : u1Color(kRed, 1);
  if (self.identityControl && attached) {
    const int identity = u1_get_identity(ctx);
    if (identity >= 2 && identity <= 8) self.identityControl.selectedSegmentIndex = identity - 2;
  }
}

// ----- Scripts -----

- (void)buildScripts {
  UIView *view = [[UIView alloc] initWithFrame:CGRectZero];
  view.backgroundColor = UIColor.clearColor;

  UIButton *newButton = u1Button(@"＋ New script", u1Color(kAccent, 1), UIColor.whiteColor,
                                 [UIFont systemFontOfSize:13 weight:UIFontWeightSemibold]);
  newButton.tag = 600;
  [newButton addTarget:self action:@selector(newScriptTapped) forControlEvents:UIControlEventTouchUpInside];
  [view addSubview:newButton];

  UILabel *hint = u1Label(@"Scripts live in Documents/UnitedOne/workspace", 
                          [UIFont systemFontOfSize:11 weight:UIFontWeightRegular], u1Color(kSub, 1));
  hint.tag = 601;
  [view addSubview:hint];

  self.scriptScroll = [[UIScrollView alloc] initWithFrame:CGRectZero];
  self.scriptScroll.tag = 602;
  self.scriptScroll.scrollEnabled = NO;
  self.scriptScroll.showsVerticalScrollIndicator = NO;
  [view addSubview:self.scriptScroll];

  self.editor = [[U1EditorView alloc] initWithFrame:CGRectZero];
  self.editor.hidden = YES;
  __weak U1Panel *weakSelf = self;
  self.editor.onCancel = ^{
    U1Panel *panel = weakSelf;
    if (!panel) return;
    panel.editor.hidden = YES;
    [panel reloadScripts];
  };
  self.editor.onSave = ^(NSString *name, NSString *code, BOOL run) {
    U1Panel *panel = weakSelf;
    if (!panel) return;
    u1_context *ctx = u1Ctx();
    if (!ctx) return;
    const int rc = u1_write_file(ctx, name.UTF8String, code.UTF8String, 0);
    if (rc != 0) {
      [panel appendLocalLine:[NSString stringWithFormat:@"save failed: %@", u1LastError(ctx, @"write error")]];
      return;
    }
    [panel appendLocalLine:[NSString stringWithFormat:@"saved %@", name]];
    if (run) {
      panel.editor.hidden = YES;
      [panel showTab:3];
      [panel appendLocalLine:[NSString stringWithFormat:@"running %@", name]];
      u1ExecuteAsync(code, [@"=" stringByAppendingString:name], ^(BOOL ok, NSString *message) {
        U1Panel *strongPanel = weakSelf;
        if (!strongPanel) return;
        if (ok) {
          [strongPanel appendLocalLine:message.length ? [NSString stringWithFormat:@"%@ finished: %@", name, message]
                                                      : [NSString stringWithFormat:@"%@ finished", name]];
        } else {
          [strongPanel appendLocalLine:[NSString stringWithFormat:@"%@ error: %@", name, message]];
        }
      });
    } else {
      panel.editor.hidden = YES;
      [panel reloadScripts];
    }
  };
  [self addSubview:self.editor];

  self.tabViews[1] = view;
  [self.content addSubview:view];
}

- (void)layoutScripts {
  UIView *view = self.tabViews[1];
  view.frame = self.content.bounds;
  const CGFloat width = view.bounds.size.width;
  const CGFloat height = view.bounds.size.height;
  UIButton *newButton = [view viewWithTag:600];
  UILabel *hint = [view viewWithTag:601];
  newButton.frame = CGRectMake(12, 8, 130, 34);
  hint.frame = CGRectMake(152, 8, width - 164, 34);
  self.scriptScroll.frame = CGRectMake(0, 50, width, MAX(1.0, height - 50));
}

- (void)reloadScripts {
  for (UIView *sub in self.scriptScroll.subviews) [sub removeFromSuperview];
  NSFileManager *manager = [NSFileManager defaultManager];
  NSArray<NSString *> *entries =
      [[manager contentsOfDirectoryAtPath:u1WorkspacePath() error:nil]
          sortedArrayUsingSelector:@selector(localizedCaseInsensitiveCompare:)];
  const CGFloat width = self.scriptScroll.bounds.size.width ?: self.content.bounds.size.width;
  CGFloat y = 4;
  NSInteger count = 0;
  for (NSString *name in entries) {
    if (![name.lowercaseString hasSuffix:@".lua"] && ![name.lowercaseString hasSuffix:@".txt"]) continue;
    UIView *row = u1Card();
    row.frame = CGRectMake(12, y, width - 24, 48);
    UILabel *label = u1Label(name, [UIFont systemFontOfSize:13 weight:UIFontWeightSemibold],
                             u1Color(kText, 1));
    label.frame = CGRectMake(12, 0, row.bounds.size.width - 90, 48);
    [row addSubview:label];
    UIButton *run = u1Button(@"Run", u1Color(kAccent, 1), UIColor.whiteColor,
                             [UIFont systemFontOfSize:12.5 weight:UIFontWeightSemibold]);
    run.frame = CGRectMake(row.bounds.size.width - 68, 10, 56, 28);
    run.tag = 700 + count;
    [run addTarget:self action:@selector(runScriptRow:) forControlEvents:UIControlEventTouchUpInside];
    [row addSubview:run];
    UITapGestureRecognizer *tap = [[UITapGestureRecognizer alloc] initWithTarget:self
                                                                         action:@selector(editScriptRow:)];
    tap.cancelsTouchesInView = NO;
    [row addGestureRecognizer:tap];
    row.tag = 720 + count;
    [self.scriptScroll addSubview:row];
    y += 56;
    ++count;
  }
  if (count == 0) {
    UILabel *empty = u1Label(@"No scripts yet — tap “＋ New script”.", 
                             [UIFont systemFontOfSize:13 weight:UIFontWeightRegular], u1Color(kSub, 1));
    empty.textAlignment = NSTextAlignmentCenter;
    empty.frame = CGRectMake(12, 30, width - 24, 40);
    [self.scriptScroll addSubview:empty];
  }
  self.scriptScroll.contentSize = CGSizeMake(width, y + 12);
  self.scriptCount = count;
  [self setNeedsLayout];
}

- (NSString *)scriptNameForRow:(UIView *)row {
  for (UIView *sub in row.subviews) {
    if ([sub isKindOfClass:[UILabel class]]) return ((UILabel *)sub).text;
  }
  return nil;
}

- (void)runScriptRow:(UIButton *)sender {
  UIView *row = sender.superview;
  NSString *name = [self scriptNameForRow:row];
  if (name.length == 0) return;
  [self openScript:name runImmediately:YES];
}

- (void)editScriptRow:(UITapGestureRecognizer *)gesture {
  const CGPoint point = [gesture locationInView:gesture.view];
  for (UIView *sub in gesture.view.subviews) {
    if ([sub isKindOfClass:[UIButton class]] && CGRectContainsPoint(sub.frame, point)) return;
  }
  NSString *name = [self scriptNameForRow:gesture.view];
  if (name.length == 0) return;
  [self openScript:name runImmediately:NO];
}

- (void)openScript:(NSString *)name runImmediately:(BOOL)run {
  u1_context *ctx = u1Ctx();
  if (!ctx) return;
  const int needed = u1_read_file(ctx, name.UTF8String, nullptr, 0);
  std::string code;
  if (needed > 0) {
    code.assign(static_cast<size_t>(needed), '\0');
    if (u1_read_file(ctx, name.UTF8String, code.data(), needed) != 0) code.clear();
    code.resize(std::strlen(code.c_str()));
  }
  NSString *source = [NSString stringWithUTF8String:code.c_str()] ?: @"";
  if (run) {
    [self showTab:3];
    [self appendLocalLine:[NSString stringWithFormat:@"running %@", name]];
    __weak U1Panel *weakSelf = self;
    u1ExecuteAsync(source, [@"=" stringByAppendingString:name], ^(BOOL ok, NSString *message) {
      U1Panel *panel = weakSelf;
      if (!panel) return;
      if (ok) {
        [panel appendLocalLine:message.length ? [NSString stringWithFormat:@"%@ finished: %@", name, message]
                                              : [NSString stringWithFormat:@"%@ finished", name]];
      } else {
        [panel appendLocalLine:[NSString stringWithFormat:@"%@ error: %@", name, message]];
      }
    });
    return;
  }
  [self.editor loadName:name code:source isNew:NO];
  self.contentScroll.contentOffset = CGPointZero;
  self.editor.hidden = NO;
  [self bringSubviewToFront:self.editor];
  [self setNeedsLayout];
}

- (void)newScriptTapped {
  [self.editor loadName:@"newscript.lua" code:@"-- UnitedOne script\nprint(\"hello from UnitedOne\")\n"
                  isNew:YES];
  self.contentScroll.contentOffset = CGPointZero;
  self.editor.hidden = NO;
  [self bringSubviewToFront:self.editor];
  [self setNeedsLayout];
}

// ----- Hub -----

- (void)buildHub {
  UIView *view = [[UIView alloc] initWithFrame:CGRectZero];
  view.backgroundColor = UIColor.clearColor;

  self.hubSearch = [[UITextField alloc] init];
  self.hubSearch.backgroundColor = u1Color(kCard, 1.0);
  self.hubSearch.textColor = u1Color(kText, 1);
  self.hubSearch.font = [UIFont systemFontOfSize:13 weight:UIFontWeightMedium];
  self.hubSearch.layer.cornerRadius = 10;
  self.hubSearch.layer.borderWidth = 1.0 / UIScreen.mainScreen.scale;
  self.hubSearch.layer.borderColor = u1Color(kStroke, 1).CGColor;
  self.hubSearch.leftView = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 10, 10)];
  self.hubSearch.leftViewMode = UITextFieldViewModeAlways;
  self.hubSearch.autocapitalizationType = UITextAutocapitalizationTypeNone;
  self.hubSearch.autocorrectionType = UITextAutocorrectionTypeNo;
  self.hubSearch.returnKeyType = UIReturnKeySearch;
  self.hubSearch.clearButtonMode = UITextFieldViewModeWhileEditing;
  self.hubSearch.attributedPlaceholder =
      [[NSAttributedString alloc] initWithString:@"Search a game (blank = trending)"
                                      attributes:@{NSForegroundColorAttributeName : u1Color(kSub, 0.8)}];
  [self.hubSearch addTarget:self
                     action:@selector(hubSearchTapped)
           forControlEvents:UIControlEventEditingDidEndOnExit];
  [view addSubview:self.hubSearch];

  UIButton *search = u1Button(@"Search", u1Color(kAccent, 1), UIColor.whiteColor,
                              [UIFont systemFontOfSize:13 weight:UIFontWeightSemibold]);
  search.tag = 1001;
  [search addTarget:self action:@selector(hubSearchTapped) forControlEvents:UIControlEventTouchUpInside];
  [view addSubview:search];

  self.hubSource = [[UISegmentedControl alloc] initWithItems:@[ @"ScriptBlox", @"RScripts" ]];
  self.hubSource.selectedSegmentIndex = 0;
  self.hubSource.backgroundColor = u1Color(kCard, 1);
  self.hubSource.selectedSegmentTintColor = u1Color(kAccent, 1);
  [self.hubSource setTitleTextAttributes:@{NSForegroundColorAttributeName : u1Color(kText, 1)}
                                forState:UIControlStateNormal];
  [self.hubSource setTitleTextAttributes:@{NSForegroundColorAttributeName : UIColor.whiteColor}
                                forState:UIControlStateSelected];
  [self.hubSource addTarget:self
                     action:@selector(hubSourceChanged:)
           forControlEvents:UIControlEventValueChanged];
  [view addSubview:self.hubSource];

  self.hubStatus = u1Label(@"Loading trending scripts…",
                           [UIFont systemFontOfSize:11 weight:UIFontWeightRegular], u1Color(kSub, 1));
  self.hubStatus.adjustsFontSizeToFitWidth = YES;
  self.hubStatus.minimumScaleFactor = 0.8;
  [view addSubview:self.hubStatus];

  self.hubScroll = [[UIScrollView alloc] initWithFrame:CGRectZero];
  self.hubScroll.scrollEnabled = NO;
  self.hubScroll.showsVerticalScrollIndicator = NO;
  [view addSubview:self.hubScroll];

  self.tabViews[2] = view;
  [self.content addSubview:view];
}

- (void)layoutHub {
  UIView *view = self.tabViews[2];
  view.frame = self.content.bounds;
  const CGFloat width = view.bounds.size.width;
  const CGFloat height = view.bounds.size.height;
  self.hubSearch.frame = CGRectMake(12, 8, width - 24 - 84, 34);
  UIButton *search = [view viewWithTag:1001];
  search.frame = CGRectMake(width - 88, 8, 76, 34);
  self.hubSource.frame = CGRectMake(12, 48, width - 24, 30);
  self.hubStatus.frame = CGRectMake(14, 84, width - 28, 16);
  self.hubScroll.frame = CGRectMake(0, 104, width, MAX(1.0, height - 104));
}

- (void)reloadHub {
  for (UIView *sub in self.hubScroll.subviews) [sub removeFromSuperview];
  const CGFloat width = self.content.bounds.size.width;
  CGFloat y = 2;
  for (NSUInteger i = 0; i < self.hubItems.count; ++i) {
    U1HubItem *item = self.hubItems[i];
    UIView *row = u1Card();
    row.frame = CGRectMake(12, y, width - 24, 72);
    UILabel *title = u1Label(item.title, [UIFont systemFontOfSize:13 weight:UIFontWeightSemibold],
                             u1Color(kText, 1));
    title.numberOfLines = 2;
    title.frame = CGRectMake(12, 7, row.bounds.size.width - 92, 36);
    [row addSubview:title];
    NSMutableArray<NSString *> *tags = [NSMutableArray array];
    [tags addObject:item.provider];
    if (item.gameName.length > 0) [tags addObject:item.gameName];
    if (item.views > 0) [tags addObject:[NSString stringWithFormat:@"%@ views", u1FormatViews(item.views)]];
    if (item.hasKey) [tags addObject:@"KEY"];
    if (item.patched) [tags addObject:@"PATCHED"];
    if (item.verified) [tags addObject:@"VERIFIED"];
    UILabel *sub = u1Label([tags componentsJoinedByString:@" · "],
                           [UIFont systemFontOfSize:10.5 weight:UIFontWeightRegular], u1Color(kSub, 1));
    sub.frame = CGRectMake(12, 46, row.bounds.size.width - 92, 16);
    [row addSubview:sub];
    UIButton *run = u1Button(@"Run", u1Color(kAccent, 1), UIColor.whiteColor,
                             [UIFont systemFontOfSize:12.5 weight:UIFontWeightSemibold]);
    run.frame = CGRectMake(row.bounds.size.width - 68, 8, 56, 28);
    run.tag = 1100 + static_cast<NSInteger>(i);
    [run addTarget:self action:@selector(hubRunTapped:) forControlEvents:UIControlEventTouchUpInside];
    [row addSubview:run];
    UIButton *save = u1Button(@"Save", u1Color(kCardAlt, 1), u1Color(kText, 1),
                              [UIFont systemFontOfSize:11.5 weight:UIFontWeightSemibold]);
    save.frame = CGRectMake(row.bounds.size.width - 68, 40, 56, 24);
    save.tag = 1300 + static_cast<NSInteger>(i);
    [save addTarget:self action:@selector(hubSaveTapped:) forControlEvents:UIControlEventTouchUpInside];
    [row addSubview:save];
    [self.hubScroll addSubview:row];
    y += 80;
  }
  if (self.hubItems.count > 0) {
    UIButton *more = u1Button(@"Load more", u1Color(kCard, 1), u1Color(kText, 1),
                              [UIFont systemFontOfSize:13 weight:UIFontWeightSemibold]);
    more.frame = CGRectMake(12, y + 2, width - 24, 36);
    [more addTarget:self action:@selector(hubLoadMore) forControlEvents:UIControlEventTouchUpInside];
    [self.hubScroll addSubview:more];
    y += 46;
  }
  self.hubScroll.contentSize = CGSizeMake(width, y + 8);
  [self setNeedsLayout];
}

- (void)hubSearchTapped {
  [self.hubSearch resignFirstResponder];
  self.hubQuery = [self.hubSearch.text
      stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]] ?: @"";
  self.hubProvider = self.hubSource.selectedSegmentIndex == 1 ? @"RScripts" : @"ScriptBlox";
  self.hubPage = 1;
  self.hubItems = [NSMutableArray array];
  [self reloadHub];
  [self hubFetchPage];
}

- (void)hubSourceChanged:(UISegmentedControl *)sender {
  self.hubProvider = sender.selectedSegmentIndex == 1 ? @"RScripts" : @"ScriptBlox";
  self.hubPage = 1;
  self.hubItems = [NSMutableArray array];
  [self reloadHub];
  [self hubFetchPage];
}

- (void)hubLoadMore {
  if (self.hubLoading) return;
  self.hubPage += 1;
  [self hubFetchPage];
}

- (void)hubFetchPage {
  if (self.hubLoading) return;
  self.hubLoading = YES;
  self.hubStatus.text = @"Loading…";
  const NSString *provider = self.hubProvider.length ? self.hubProvider : @"ScriptBlox";
  const NSString *query = self.hubQuery ?: @"";
  const NSInteger page = self.hubPage > 0 ? self.hubPage : 1;
  __weak U1Panel *weakSelf = self;
  u1HubFetch((NSString *)provider, (NSString *)query, page,
             ^(NSArray<U1HubItem *> *items, NSString *error) {
               U1Panel *panel = weakSelf;
               if (!panel) return;
               panel.hubLoading = NO;
               if (error) {
                 panel.hubStatus.text = [NSString stringWithFormat:@"%@ error: %@", provider, error];
                 return;
               }
               if (page == 1) panel.hubItems = [NSMutableArray array];
               [panel.hubItems addObjectsFromArray:items];
               panel.hubStatus.text = panel.hubItems.count > 0
                   ? [NSString stringWithFormat:@"%lu scripts from %@ (page %ld)",
                                                (unsigned long)panel.hubItems.count, provider,
                                                (long)page]
                   : [NSString stringWithFormat:@"No results on %@", provider];
               [panel reloadHub];
             });
}

- (void)hubRunTapped:(UIButton *)sender {
  const NSInteger index = sender.tag - 1100;
  if (index < 0 || index >= static_cast<NSInteger>(self.hubItems.count)) return;
  U1HubItem *item = self.hubItems[index];
  [self showTab:3];
  [self appendLocalLine:[NSString stringWithFormat:@"hub: running %@ (%@)", item.title, item.provider]];
  __weak U1Panel *weakSelf = self;
  u1ExecuteAsync(item.loader, @"=hub", ^(BOOL ok, NSString *message) {
    U1Panel *panel = weakSelf;
    if (!panel) return;
    if (ok) {
      [panel appendLocalLine:message.length > 0
                                 ? [NSString stringWithFormat:@"hub: %@ finished: %@", item.title, message]
                                 : [NSString stringWithFormat:@"hub: %@ finished", item.title]];
    } else {
      [panel appendLocalLine:[NSString stringWithFormat:@"hub: %@ error: %@", item.title, message]];
    }
  });
}

- (void)hubSaveTapped:(UIButton *)sender {
  const NSInteger index = sender.tag - 1300;
  if (index < 0 || index >= static_cast<NSInteger>(self.hubItems.count)) return;
  U1HubItem *item = self.hubItems[index];
  u1_context *ctx = u1Ctx();
  if (!ctx) return;
  NSMutableString *name = [NSMutableString string];
  NSString *title = item.title ?: @"script";
  for (NSUInteger i = 0; i < title.length && name.length < 40; ++i) {
    const unichar c = [title characterAtIndex:i];
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
      [name appendFormat:@"%C", c];
    } else if (name.length > 0 && ![name hasSuffix:@"_"]) {
      [name appendString:@"_"];
    }
  }
  if (name.length == 0) name = [NSMutableString stringWithString:@"hub_script"];
  [name appendString:@".lua"];
  const int rc = u1_write_file(ctx, name.UTF8String, item.loader.UTF8String, 0);
  if (rc == 0) {
    [self appendLocalLine:[NSString stringWithFormat:@"hub: saved %@", name]];
  } else {
    [self appendLocalLine:[NSString stringWithFormat:@"hub: save failed: %@", u1LastError(ctx, @"write error")]];
  }
}

// ----- Console -----


- (void)buildConsole {
  UIView *view = [[UIView alloc] initWithFrame:CGRectZero];
  view.backgroundColor = UIColor.clearColor;

  UILabel *title = u1Label(@"Output", [UIFont systemFontOfSize:13 weight:UIFontWeightSemibold],
                            u1Color(kSub, 1));
  title.tag = 800;
  [view addSubview:title];

  UIButton *clear = u1Button(@"Clear", u1Color(kCard, 1), u1Color(kSub, 1),
                             [UIFont systemFontOfSize:12 weight:UIFontWeightSemibold]);
  clear.tag = 801;
  [clear addTarget:self action:@selector(clearConsoleTapped) forControlEvents:UIControlEventTouchUpInside];
  [view addSubview:clear];

  self.consoleView = [[UITextView alloc] initWithFrame:CGRectZero];
  self.consoleView.backgroundColor = u1Color(kCard, 1.0);
  self.consoleView.textColor = u1Color(kText, 1);
  self.consoleView.font = [UIFont monospacedSystemFontOfSize:11 weight:UIFontWeightRegular];
  self.consoleView.editable = NO;
  self.consoleView.selectable = YES;
  self.consoleView.layer.cornerRadius = 12;
  self.consoleView.layer.borderWidth = 1.0 / UIScreen.mainScreen.scale;
  self.consoleView.layer.borderColor = u1Color(kStroke, 1).CGColor;
  self.consoleView.textContainerInset = UIEdgeInsetsMake(8, 6, 8, 6);
  self.consoleView.tag = 802;
  [view addSubview:self.consoleView];

  self.tabViews[3] = view;
  [self.content addSubview:view];
}

- (void)layoutConsole {
  UIView *view = self.tabViews[3];
  view.frame = self.content.bounds;
  const CGFloat width = view.bounds.size.width;
  const CGFloat height = view.bounds.size.height;
  UILabel *title = [view viewWithTag:800];
  UIButton *clear = [view viewWithTag:801];
  title.frame = CGRectMake(16, 8, 120, 30);
  clear.frame = CGRectMake(width - 78, 8, 66, 28);
  self.consoleView.frame = CGRectMake(12, 44, width - 24, height - 44 - 12);
}

- (void)refreshConsole {
  NSString *text = u1TailOfConsole(6000);
  self.consoleView.text = text;
  if (text.length > 0) {
    [self.consoleView scrollRangeToVisible:NSMakeRange(text.length - 1, 1)];
  }
}

- (void)appendLocalLine:(NSString *)line {
  NSString *stamp = [NSString stringWithFormat:@"[ui] %@\n", line ?: @""];
  u1_ios_log_line(stamp.UTF8String);
  if (self.activeTab == 3) [self refreshConsole];
}

- (void)clearConsoleTapped {
  [[NSFileManager defaultManager] createFileAtPath:u1ConsoleLogPath()
                                          contents:[NSData data]
                                        attributes:nil];
  [self refreshConsole];
}

// ----- Settings -----

- (void)buildSettings {
  UIView *view = [[UIView alloc] initWithFrame:CGRectZero];
  view.backgroundColor = UIColor.clearColor;

  UIView *card = u1Card();
  card.tag = 900;
  [view addSubview:card];

  UILabel *idLabel = u1Label(@"Thread identity", [UIFont systemFontOfSize:13 weight:UIFontWeightMedium],
                             u1Color(kSub, 1));
  idLabel.tag = 901;
  [card addSubview:idLabel];
  self.identityControl =
      [[UISegmentedControl alloc] initWithItems:@[ @"2", @"3", @"4", @"5", @"6", @"7", @"8" ]];
  self.identityControl.tag = 902;
  self.identityControl.selectedSegmentIndex = 6;
  self.identityControl.backgroundColor = u1Color(kCardAlt, 1);
  self.identityControl.selectedSegmentTintColor = u1Color(kAccent, 1);
  [self.identityControl setTitleTextAttributes:@{NSForegroundColorAttributeName : u1Color(kText, 1)}
                                      forState:UIControlStateNormal];
  [self.identityControl setTitleTextAttributes:@{NSForegroundColorAttributeName : UIColor.whiteColor}
                                      forState:UIControlStateSelected];
  [self.identityControl addTarget:self
                           action:@selector(identityChanged:)
                 forControlEvents:UIControlEventValueChanged];
  [card addSubview:self.identityControl];

  UILabel *autoLabel = u1Label(@"Attach automatically", [UIFont systemFontOfSize:13 weight:UIFontWeightMedium],
                               u1Color(kSub, 1));
  autoLabel.tag = 903;
  [card addSubview:autoLabel];
  self.autoAttachSwitch = [[UISwitch alloc] init];
  self.autoAttachSwitch.tag = 904;
  self.autoAttachSwitch.onTintColor = u1Color(kAccent, 1);
  self.autoAttachSwitch.on = ![[NSUserDefaults standardUserDefaults] boolForKey:@"u1_auto_attach_off"];
  [self.autoAttachSwitch addTarget:self
                            action:@selector(autoAttachChanged:)
                  forControlEvents:UIControlEventValueChanged];
  [card addSubview:self.autoAttachSwitch];

  UILabel *buttonLabel = u1Label(@"Show floating button", [UIFont systemFontOfSize:13 weight:UIFontWeightMedium],
                                 u1Color(kSub, 1));
  buttonLabel.tag = 905;
  [card addSubview:buttonLabel];
  self.buttonSwitch = [[UISwitch alloc] init];
  self.buttonSwitch.tag = 906;
  self.buttonSwitch.onTintColor = u1Color(kAccent, 1);
  self.buttonSwitch.on = YES;
  [self.buttonSwitch addTarget:self
                        action:@selector(buttonSwitchChanged:)
              forControlEvents:UIControlEventValueChanged];
  [card addSubview:self.buttonSwitch];

  UILabel *about = u1Label(@"UnitedOne 1.0 · iOS\nRoblox 2.751.1608 · bundled offsets\nConsole: http://127.0.0.1:38470/", 
                           [UIFont systemFontOfSize:11.5 weight:UIFontWeightRegular], u1Color(kSub, 1));
  about.tag = 907;
  about.numberOfLines = 3;
  [view addSubview:about];

  self.tabViews[4] = view;
  [self.content addSubview:view];
}

- (void)layoutSettings {
  UIView *view = self.tabViews[4];
  view.frame = self.content.bounds;
  const CGFloat width = view.bounds.size.width;
  UIView *card = [view viewWithTag:900];
  card.frame = CGRectMake(12, 8, width - 24, 178);
  UILabel *idLabel = [card viewWithTag:901];
  idLabel.frame = CGRectMake(14, 10, 160, 20);
  self.identityControl.frame = CGRectMake(14, 36, card.bounds.size.width - 28, 32);
  UILabel *autoLabel = [card viewWithTag:903];
  autoLabel.frame = CGRectMake(14, 80, 180, 32);
  self.autoAttachSwitch.frame = CGRectMake(card.bounds.size.width - 65, 80, 51, 31);
  UILabel *buttonLabel = [card viewWithTag:905];
  buttonLabel.frame = CGRectMake(14, 128, 180, 32);
  self.buttonSwitch.frame = CGRectMake(card.bounds.size.width - 65, 128, 51, 31);
  UILabel *about = [view viewWithTag:907];
  about.frame = CGRectMake(16, 198, width - 32, 60);
}

- (void)identityChanged:(UISegmentedControl *)sender {
  u1_context *ctx = u1Ctx();
  if (!ctx) return;
  const int identity = static_cast<int>(sender.selectedSegmentIndex) + 2;
  u1_set_identity(ctx, identity);
  [self appendLocalLine:[NSString stringWithFormat:@"thread identity set to %d", identity]];
  [self refreshStatus];
}

- (void)autoAttachChanged:(UISwitch *)sender {
  [[NSUserDefaults standardUserDefaults] setBool:!sender.on forKey:@"u1_auto_attach_off"];
}

- (void)buttonSwitchChanged:(UISwitch *)sender {
  NSNotificationCenter *center = [NSNotificationCenter defaultCenter];
  [center postNotificationName:@"U1ButtonVisibilityChanged"
                        object:nil
                      userInfo:@{@"visible" : @(sender.on)}];
}

@end

// ---------------------------------------------------------------------------
// Overlay controller (owns the floating button, the panel and the auto-attach
// timer)
// ---------------------------------------------------------------------------

// Full-screen container that lets every touch that does not land on one of our
// own controls fall through to Roblox's views underneath.
@interface U1PassthroughView : UIView
@end

@implementation U1PassthroughView
- (UIView *)hitTest:(CGPoint)point withEvent:(UIEvent *)event {
  UIView *hit = [super hitTest:point withEvent:event];
  return hit == self ? nil : hit;
}
@end

@interface U1Overlay : NSObject
@property(nonatomic, strong) UIView *root;
@property(nonatomic, strong) U1FloatingButton *fab;
@property(nonatomic, strong) U1Panel *panel;
@property(nonatomic, strong) NSTimer *timer;
@property(nonatomic, assign) BOOL panelVisible;
@property(nonatomic, assign) BOOL attaching;
@property(nonatomic, assign) BOOL fabPositioned;
@property(nonatomic, assign) CGPoint savedFabCenter;
@property(nonatomic, assign) NSTimeInterval lastUpdateCheck;
+ (instancetype)shared;
- (void)start;
@end

@implementation U1Overlay

+ (instancetype)shared {
  static U1Overlay *instance = nil;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    instance = [[U1Overlay alloc] init];
  });
  return instance;
}

- (UIWindow *)keyWindow {
  for (UIScene *scene in UIApplication.sharedApplication.connectedScenes) {
    if (![scene isKindOfClass:[UIWindowScene class]]) continue;
    for (UIWindow *candidate in ((UIWindowScene *)scene).windows) {
      if (candidate.isKeyWindow) return candidate;
    }
  }
  return nil;
}

- (void)start {
  dispatch_async(dispatch_get_main_queue(), ^{
    [self setupViews];
    [self attachToWindow];
    self.timer = [NSTimer scheduledTimerWithTimeInterval:1.0
                                                 target:self
                                               selector:@selector(tick)
                                               userInfo:nil
                                                repeats:YES];
    [[NSRunLoop mainRunLoop] addTimer:self.timer forMode:NSRunLoopCommonModes];
    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(buttonVisibility:)
                                                 name:@"U1ButtonVisibilityChanged"
                                               object:nil];
  });
}

- (void)setupViews {
  if (self.root) return;
  self.root = [[U1PassthroughView alloc] initWithFrame:CGRectZero];
  self.root.backgroundColor = UIColor.clearColor;
  self.root.userInteractionEnabled = YES;

  const CGFloat size = 56;
  self.fab = [[U1FloatingButton alloc] initWithFrame:CGRectMake(0, 0, size, size)];
  [self.fab addTarget:self action:@selector(fabTapped) forControlEvents:UIControlEventTouchUpInside];
  UIPanGestureRecognizer *pan = [[UIPanGestureRecognizer alloc] initWithTarget:self
                                                                       action:@selector(fabPanned:)];
  [self.fab addGestureRecognizer:pan];
  [self.root addSubview:self.fab];

  NSUserDefaults *defaults = [NSUserDefaults standardUserDefaults];
  if ([defaults objectForKey:@"u1_fab_x"]) {
    self.savedFabCenter = CGPointMake([defaults doubleForKey:@"u1_fab_x"],
                                       [defaults doubleForKey:@"u1_fab_y"]);
  }

  self.panel = [[U1Panel alloc] initWithFrame:CGRectZero];
  self.panel.hidden = YES;
  __weak U1Overlay *weakSelf = self;
  self.panel.onClose = ^{
    U1Overlay *overlay = weakSelf;
    if (!overlay) return;
    overlay.panel.hidden = YES;
    overlay.panelVisible = NO;
    overlay.fab.hidden = NO;
  };
  [self.root addSubview:self.panel];
}

- (void)attachToWindow {
  UIWindow *window = [self keyWindow];
  if (!window || !self.root) return;
  if (self.root.superview != window) {
    self.root.frame = window.bounds;
    [window addSubview:self.root];
  }
  [window bringSubviewToFront:self.root];
  self.root.frame = window.bounds;
  [self layout];
}

- (void)layout {
  const CGSize size = self.root.bounds.size;
  if (size.width <= 0 || size.height <= 0) return;
  const CGFloat panelWidth = MIN(400.0, size.width - 20.0);
  const CGFloat panelHeight = MIN(620.0, size.height - 24.0);
  const CGFloat panelX = (size.width - panelWidth) / 2.0;
  const CGFloat panelY = MAX(12.0, (size.height - panelHeight) / 2.0 - 10.0);
  self.panel.frame = CGRectMake(panelX, panelY, panelWidth, panelHeight);
  if (!self.fabPositioned) {
    self.fabPositioned = YES;
    if (self.savedFabCenter.x > 0 || self.savedFabCenter.y > 0) {
      self.fab.center = CGPointMake(self.savedFabCenter.x * size.width,
                                    self.savedFabCenter.y * size.height);
    } else {
      self.fab.center = CGPointMake(size.width - 14.0 - 28.0, size.height * 0.30);
    }
  }
  // Keep the floating button inside the screen.
  CGRect f = self.fab.frame;
  f.origin.x = MIN(MAX(6.0, f.origin.x), MAX(6.0, size.width - f.size.width - 6.0));
  f.origin.y = MIN(MAX(12.0, f.origin.y), MAX(12.0, size.height - f.size.height - 12.0));
  self.fab.frame = f;
}

- (void)tick {
  [self attachToWindow];
  [self.panel refreshStatus];
  [self autoAttachIfNeeded];
  [self checkForUpdate];
}

// Fetches version.json from the install page (at most once every 10 minutes)
// and offers an in-place update when the published build id differs from the
// one compiled into this dylib.
- (void)checkForUpdate {
  const NSTimeInterval now = [NSDate date].timeIntervalSince1970;
  if (self.lastUpdateCheck > 0 && now - self.lastUpdateCheck < 600) return;
  self.lastUpdateCheck = now;
  const NSString *installed = @(U1_BUILD_ID);
  NSString *urlText = [NSString stringWithFormat:@"%s?t=%.0f", kUpdateVersionUrl, now];
  NSURL *url = [NSURL URLWithString:urlText];
  if (!url) return;
  NSMutableURLRequest *request =
      [NSMutableURLRequest requestWithURL:url
                              cachePolicy:NSURLRequestReloadIgnoringLocalCacheData
                          timeoutInterval:10.0];
  __weak U1Overlay *weakSelf = self;
  NSURLSessionDataTask *task = [[NSURLSession sharedSession]
      dataTaskWithRequest:request
                completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
                  if (error || !data) return;
                  NSDictionary *json = [NSJSONSerialization JSONObjectWithData:data
                                                                       options:0
                                                                         error:nil];
                  if (![json isKindOfClass:NSDictionary.class]) return;
                  NSString *build = json[@"build"];
                  if (![build isKindOfClass:NSString.class] || build.length == 0) return;
                  if ([build isEqualToString:(NSString *)installed]) return;
                  NSCharacterSet *allowed =
                      [NSCharacterSet characterSetWithCharactersInString:
                                          @"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~"];
                  NSString *manifest = [@(kUpdateManifestUrl)
                      stringByAddingPercentEncodingWithAllowedCharacters:allowed];
                  if (manifest.length == 0) return;
                  NSString *install =
                      [NSString stringWithFormat:@"itms-services://?action=download-manifest&url=%@",
                                                 manifest];
                  dispatch_async(dispatch_get_main_queue(), ^{
                    U1Overlay *overlay = weakSelf;
                    if (!overlay) return;
                    [overlay.panel showUpdate:build installUrl:install];
                    [overlay.fab setUpdateAvailable:YES];
                  });
                }];
  [task resume];
}

- (void)autoAttachIfNeeded {
  if (self.attaching) return;
  u1_context *ctx = u1Ctx();
  if (!ctx || u1_is_attached(ctx)) return;
  if ([[NSUserDefaults standardUserDefaults] boolForKey:@"u1_auto_attach_off"]) return;
  if (UIApplication.sharedApplication.applicationState != UIApplicationStateActive) return;
  self.attaching = YES;
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    NSString *error = nil;
    const BOOL ok = u1AttachNow(&error);
    dispatch_async(dispatch_get_main_queue(), ^{
      self.attaching = NO;
      if (ok) {
        u1Log([NSString stringWithFormat:@"build %s", U1_BUILD_ID]);
        u1Log(@"auto-attached");
        [self.panel appendLocalLine:@"attached automatically"];
        [self.panel refreshStatus];
      }
    });
  });
}

- (void)buttonVisibility:(NSNotification *)note {
  const BOOL visible = [note.userInfo[@"visible"] boolValue];
  self.fab.hidden = !visible;
}

- (void)fabTapped {
  self.panelVisible = !self.panelVisible;
  self.panel.hidden = !self.panelVisible;
  if (self.panelVisible) {
    [self attachToWindow];
    [self.panel refreshStatus];
    [self.panel showTab:self.panel.activeTab >= 0 ? self.panel.activeTab : 0];
    self.fab.hidden = YES;
    self.lastUpdateCheck = 0;
    [self checkForUpdate];
  } else {
    self.fab.hidden = NO;
  }
}

- (void)fabPanned:(UIPanGestureRecognizer *)pan {
  UIView *view = pan.view;
  CGPoint translation = [pan translationInView:self.root];
  view.center = CGPointMake(view.center.x + translation.x, view.center.y + translation.y);
  [pan setTranslation:CGPointZero inView:self.root];
  if (pan.state == UIGestureRecognizerStateEnded ||
      pan.state == UIGestureRecognizerStateCancelled) {
    [self layout];
    const CGSize size = self.root.bounds.size;
    if (size.width > 0 && size.height > 0) {
      NSUserDefaults *defaults = [NSUserDefaults standardUserDefaults];
      [defaults setDouble:view.center.x / size.width forKey:@"u1_fab_x"];
      [defaults setDouble:view.center.y / size.height forKey:@"u1_fab_y"];
    }
  }
}

@end

extern "C" void u1_ios_ui_start(void) {
  [[U1Overlay shared] start];
}

extern "C" void u1_ios_ui_set_visible(int visible) {
  U1Overlay *overlay = [U1Overlay shared];
  dispatch_async(dispatch_get_main_queue(), ^{
    overlay.fab.hidden = visible == 0;
  });
}
