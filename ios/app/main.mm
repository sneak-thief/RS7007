// RS7000 for iPad: the standalone app.  The audio callback renders the machine directly (rs7k::Engine, no buffering
// of its own: the only latency is the I/O buffer); the front panel is the browser panel (ui/dist/rs7000_panel.html),
// served by the engine on 127.0.0.1 and shown in a WKWebView; CoreMIDI sources and a virtual destination feed MIDI IN.
//
// The ROMs are the user's: imported with the Files picker (or copied into the app's folder in Files) and never
// bundled.  Documents/ holds real.bin (4 MB flash), ic93_style.bin (2 MB), wave.bin (16 MB), and what the app saves:
// sram.bin, flash_state.bin (the flash as the OS last left it) and rs7k_diag.txt.  Documents/Card/ is the SmartMedia
// card: built from the folder at launch, and what the OS saves to the card is written back into it.
#import <AVFoundation/AVFoundation.h>
#import <CoreMIDI/CoreMIDI.h>
#import <UIKit/UIKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <WebKit/WebKit.h>
#import <objc/runtime.h>

#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "rs7k_engine.hpp"

static std::unique_ptr<rs7k::Engine> g_engine;

static NSString* docs() { return NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES).firstObject; }
static NSString* doc(NSString* name) { return [docs() stringByAppendingPathComponent:name]; }

static std::vector<uint8_t> slurp(NSString* path) {
    std::ifstream f(path.fileSystemRepresentation, std::ios::binary);
    if (!f) return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
static bool spit(NSString* path, const std::vector<uint8_t>& v) {
    NSString* tmp = [path stringByAppendingString:@".tmp"];
    {
        std::ofstream f(tmp.fileSystemRepresentation, std::ios::binary);
        if (!f) return false;
        f.write(reinterpret_cast<const char*>(v.data()), std::streamsize(v.size()));
        if (!f) return false;
    }
    return rename(tmp.fileSystemRepresentation, path.fileSystemRepresentation) == 0;   // never a half-written file
}
static bool roms_present() {
    NSFileManager* fm = NSFileManager.defaultManager;
    return [fm fileExistsAtPath:doc(@"real.bin")] && [fm fileExistsAtPath:doc(@"ic93_style.bin")] && [fm fileExistsAtPath:doc(@"wave.bin")];
}

// ---- diagnostics: Documents/rs7k_diag.txt, every 5 s -------------------------------------------------------------
static void diag(NSString* line) {
    static FILE* f = std::fopen(doc(@"rs7k_diag.txt").fileSystemRepresentation, "a");
    NSString* s = [NSString stringWithFormat:@"%@ %@\n", [NSDate date], line];
    if (f) { std::fputs(s.UTF8String, f); std::fflush(f); }
    std::fputs(s.UTF8String, stderr);
}

// ---- CoreMIDI ----------------------------------------------------------------------------------------------------
static MIDIClientRef g_midi_client;
static MIDIPortRef g_midi_in;
static MIDIEndpointRef g_midi_dest;

static void midi_packets(const MIDIPacketList* list) {
    if (!g_engine) return;
    const MIDIPacket* p = &list->packet[0];
    for (UInt32 i = 0; i < list->numPackets; ++i) {
        g_engine->midi_in(p->data, p->length);
        p = MIDIPacketNext(p);
    }
}

static void midi_connect_sources() {
    for (ItemCount i = 0, n = MIDIGetNumberOfSources(); i < n; ++i) MIDIPortConnectSource(g_midi_in, MIDIGetSource(i), nullptr);
}

static void midi_start() {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    MIDIClientCreateWithBlock(CFSTR("RS7000"), &g_midi_client, ^(const MIDINotification* n) {
        if (n->messageID == kMIDIMsgSetupChanged) midi_connect_sources();
    });
    MIDIInputPortCreateWithBlock(g_midi_client, CFSTR("RS7000 in"), &g_midi_in, ^(const MIDIPacketList* l, void*) { midi_packets(l); });
    MIDIDestinationCreateWithBlock(g_midi_client, CFSTR("RS7000"), &g_midi_dest, ^(const MIDIPacketList* l, void*) { midi_packets(l); });
#pragma clang diagnostic pop
    midi_connect_sources();
}

// ---- audio -------------------------------------------------------------------------------------------------------
static AVAudioEngine* g_audio;

static bool audio_start(NSString** why) {
    AVAudioSession* s = AVAudioSession.sharedInstance;
    NSError* e = nil;
    [s setCategory:AVAudioSessionCategoryPlayback withOptions:AVAudioSessionCategoryOptionMixWithOthers error:&e];
    [s setPreferredSampleRate:44100 error:nil];
    [s setPreferredIOBufferDuration:128.0 / 44100.0 error:nil];
    if (![s setActive:YES error:&e]) { *why = e.localizedDescription; return false; }

    g_audio = [AVAudioEngine new];
    AVAudioFormat* fmt = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:44100 channels:2];
    AVAudioSourceNode* src = [[AVAudioSourceNode alloc] initWithFormat:fmt renderBlock:^OSStatus(BOOL*, const AudioTimeStamp*, AVAudioFrameCount frames, AudioBufferList* out) {
        float* l = static_cast<float*>(out->mBuffers[0].mData);
        float* r = out->mNumberBuffers > 1 ? static_cast<float*>(out->mBuffers[1].mData) : l;
        g_engine->render(l, r, frames);
        return noErr;
    }];
    [g_audio attachNode:src];
    [g_audio connect:src to:g_audio.mainMixerNode format:fmt];
    if (![g_audio startAndReturnError:&e]) { *why = e.localizedDescription; return false; }
    g_engine->set_output_latency(s.outputLatency + s.IOBufferDuration);   // the piano roll's play head follows the speaker
    diag([NSString stringWithFormat:@"audio: route %.0f Hz, I/O buffer %.2f ms (%.0f frames at 44.1k)", s.sampleRate,
                                    s.IOBufferDuration * 1000, s.IOBufferDuration * 44100]);
    [NSNotificationCenter.defaultCenter addObserverForName:AVAudioEngineConfigurationChangeNotification object:g_audio queue:NSOperationQueue.mainQueue
                                                usingBlock:^(NSNotification*) { NSError* err = nil; [g_audio startAndReturnError:&err]; diag(@"audio: restarted after a configuration change"); }];
    [NSNotificationCenter.defaultCenter addObserverForName:AVAudioSessionInterruptionNotification object:nil queue:NSOperationQueue.mainQueue
                                                usingBlock:^(NSNotification* n) {
        if ([n.userInfo[AVAudioSessionInterruptionTypeKey] unsignedIntegerValue] == AVAudioSessionInterruptionTypeEnded) {
            [AVAudioSession.sharedInstance setActive:YES error:nil];
            [g_audio startAndReturnError:nil];
        }
    }];
    return true;
}

static void save_state() {
    if (!g_engine) return;
    std::vector<uint8_t> sram, flash;
    std::string card_note;
    if (g_audio.isRunning) {                               // the audio thread owns the machine: it takes the copy
        g_engine->request_snapshot();
        for (int i = 0; i < 100 && !g_engine->take_snapshot(sram, flash, &card_note); ++i) [NSThread sleepForTimeInterval:0.005];
    } else {
        g_engine->snapshot_now();
        g_engine->take_snapshot(sram, flash, &card_note);
    }
    if (!card_note.empty()) diag([NSString stringWithUTF8String:card_note.c_str()]);
    if (sram.empty()) { diag(@"save: no snapshot (audio not running?)"); return; }
    const bool ok = spit(doc(@"sram.bin"), sram) && spit(doc(@"flash_state.bin"), flash);
    diag(ok ? @"save: sram.bin + flash_state.bin" : @"save: FAILED");
}

// ---- UI ----------------------------------------------------------------------------------------------------------
// ---- hardware keyboard ----------------------------------------------------------------------------------------------
// WebKit hands a page that has no text field focused only the modifier keys as real key events: every other key
// reached the page as a copy the view controller made, without the Alt and Cmd flags, with UIKit's key names
// ("UIKeyInputUpArrow"), sent at the window (so the Piano Roll never had its keys) and with no key repeat.  So the
// app takes the keys itself: RS7App passes each key press to KeyRouter before anything else sees it, and the router
// gives the page a KeyboardEvent (web code and key, all four modifiers) at the focused element, with key repeat of
// its own.  A text field with the focus (the page tells the router through "rs7kfocus") gets its keys the normal way.
static NSString* key_code_name(UIKeyboardHIDUsage u) {
    if (u >= UIKeyboardHIDUsageKeyboardA && u <= UIKeyboardHIDUsageKeyboardZ)
        return [NSString stringWithFormat:@"Key%c", char('A' + (u - UIKeyboardHIDUsageKeyboardA))];
    if (u >= UIKeyboardHIDUsageKeyboard1 && u <= UIKeyboardHIDUsageKeyboard9)
        return [NSString stringWithFormat:@"Digit%d", int(1 + (u - UIKeyboardHIDUsageKeyboard1))];
    if (u >= UIKeyboardHIDUsageKeyboardF1 && u <= UIKeyboardHIDUsageKeyboardF12)
        return [NSString stringWithFormat:@"F%d", int(1 + (u - UIKeyboardHIDUsageKeyboardF1))];
    switch (u) {
    case UIKeyboardHIDUsageKeyboard0: return @"Digit0";
    case UIKeyboardHIDUsageKeyboardReturnOrEnter: return @"Enter";
    case UIKeyboardHIDUsageKeypadEnter: return @"NumpadEnter";
    case UIKeyboardHIDUsageKeyboardEscape: return @"Escape";
    case UIKeyboardHIDUsageKeyboardDeleteOrBackspace: return @"Backspace";
    case UIKeyboardHIDUsageKeyboardTab: return @"Tab";
    case UIKeyboardHIDUsageKeyboardSpacebar: return @"Space";
    case UIKeyboardHIDUsageKeyboardHyphen: return @"Minus";
    case UIKeyboardHIDUsageKeyboardEqualSign: return @"Equal";
    case UIKeyboardHIDUsageKeyboardOpenBracket: return @"BracketLeft";
    case UIKeyboardHIDUsageKeyboardCloseBracket: return @"BracketRight";
    case UIKeyboardHIDUsageKeyboardBackslash: return @"Backslash";
    case UIKeyboardHIDUsageKeyboardSemicolon: return @"Semicolon";
    case UIKeyboardHIDUsageKeyboardQuote: return @"Quote";
    case UIKeyboardHIDUsageKeyboardGraveAccentAndTilde: return @"Backquote";
    case UIKeyboardHIDUsageKeyboardComma: return @"Comma";
    case UIKeyboardHIDUsageKeyboardPeriod: return @"Period";
    case UIKeyboardHIDUsageKeyboardSlash: return @"Slash";
    case UIKeyboardHIDUsageKeyboardDeleteForward: return @"Delete";
    case UIKeyboardHIDUsageKeyboardRightArrow: return @"ArrowRight";
    case UIKeyboardHIDUsageKeyboardLeftArrow: return @"ArrowLeft";
    case UIKeyboardHIDUsageKeyboardDownArrow: return @"ArrowDown";
    case UIKeyboardHIDUsageKeyboardUpArrow: return @"ArrowUp";
    case UIKeyboardHIDUsageKeyboardPageUp: return @"PageUp";
    case UIKeyboardHIDUsageKeyboardPageDown: return @"PageDown";
    case UIKeyboardHIDUsageKeyboardHome: return @"Home";
    case UIKeyboardHIDUsageKeyboardEnd: return @"End";
    case UIKeyboardHIDUsageKeyboardLeftControl: return @"ControlLeft";
    case UIKeyboardHIDUsageKeyboardRightControl: return @"ControlRight";
    case UIKeyboardHIDUsageKeyboardLeftShift: return @"ShiftLeft";
    case UIKeyboardHIDUsageKeyboardRightShift: return @"ShiftRight";
    case UIKeyboardHIDUsageKeyboardLeftAlt: return @"AltLeft";
    case UIKeyboardHIDUsageKeyboardRightAlt: return @"AltRight";
    case UIKeyboardHIDUsageKeyboardLeftGUI: return @"MetaLeft";
    case UIKeyboardHIDUsageKeyboardRightGUI: return @"MetaRight";
    default: return nil;
    }
}
static bool is_modifier(UIKeyboardHIDUsage u) { return u >= UIKeyboardHIDUsageKeyboardLeftControl && u <= UIKeyboardHIDUsageKeyboardRightGUI; }
// KeyboardEvent.key: the name for the keys that have one, else the character (without Ctrl/Alt/Cmd applied).
static NSString* web_key(UIKey* k, NSString* code) {
    static NSSet* named = [NSSet setWithArray:@[@"Enter", @"Escape", @"Backspace", @"Tab", @"Delete", @"ArrowRight", @"ArrowLeft",
                                                @"ArrowDown", @"ArrowUp", @"PageUp", @"PageDown", @"Home", @"End"]];
    if ([named containsObject:code] || [code hasPrefix:@"F"]) return code;
    if ([code isEqualToString:@"NumpadEnter"]) return @"Enter";
    if ([code hasPrefix:@"Control"]) return @"Control";
    if ([code hasPrefix:@"Shift"]) return @"Shift";
    if ([code hasPrefix:@"Alt"]) return @"Alt";
    if ([code hasPrefix:@"Meta"]) return @"Meta";
    const bool plain = !(k.modifierFlags & (UIKeyModifierControl | UIKeyModifierAlternate | UIKeyModifierCommand));
    return (plain && k.characters.length ? k.characters : k.charactersIgnoringModifiers) ?: @"";
}
static int web_mods(UIKeyModifierFlags f) {         // the page script's bits: 1 Alt, 2 Ctrl, 4 Shift, 8 Cmd
    return (f & UIKeyModifierAlternate ? 1 : 0) | (f & UIKeyModifierControl ? 2 : 0) | (f & UIKeyModifierShift ? 4 : 0) | (f & UIKeyModifierCommand ? 8 : 0);
}

@interface KeyRouter : NSObject <WKScriptMessageHandler>
@property(weak, nonatomic) WKWebView* web;
@end
@implementation KeyRouter {
    BOOL _typing;                                    // a text field on the page has the focus
    NSMutableDictionary<NSNumber*, NSArray*>* _held; // HID usage -> @[code, key] sent with its keydown
    NSTimer* _repeat;
}
+ (NSString*)pageScript {
    return @"(() => {"
            "const text = (a) => !!a && (a.tagName === 'INPUT' || a.tagName === 'TEXTAREA') && a.type !== 'range' && a.type !== 'checkbox';"
            "const tell = () => window.webkit.messageHandlers.rs7kfocus.postMessage(text(document.activeElement));"
            "addEventListener('focusin', tell); addEventListener('focusout', () => setTimeout(tell, 0));"
            "window.__rs7kKey = (type, code, key, m, repeat) => (document.activeElement || document.body || document).dispatchEvent("
            "  new KeyboardEvent(type, {code, key, altKey: !!(m & 1), ctrlKey: !!(m & 2), shiftKey: !!(m & 4), metaKey: !!(m & 8),"
            "                           repeat, bubbles: true, cancelable: true}));"
            "})();";
}
- (instancetype)init { if ((self = [super init])) _held = [NSMutableDictionary dictionary]; return self; }
- (void)userContentController:(WKUserContentController*)c didReceiveScriptMessage:(WKScriptMessage*)m { _typing = [m.body boolValue]; }

- (void)send:(NSString*)type code:(NSString*)code key:(NSString*)key mods:(int)mods repeat:(BOOL)repeat {
    NSData* d = [NSJSONSerialization dataWithJSONObject:@[type, code, key, @(mods), @(repeat)] options:0 error:nil];
    NSString* args = [[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding];   // [...] -> the call's arguments
    [self.web evaluateJavaScript:[NSString stringWithFormat:@"window.__rs7kKey && __rs7kKey(...%@)", args] completionHandler:nil];
}
// YES: the press was the router's (nothing else gets it).
- (BOOL)handle:(UIPress*)p {
    if (!self.web || !p.key) return NO;
    NSNumber* hid = @(p.key.keyCode);
    if (p.phase == UIPressPhaseBegan) {
        if (_typing) return NO;
        NSString* code = key_code_name(p.key.keyCode);
        if (!code) return NO;                        // Globe, Caps Lock, media keys: the system's
        NSString* key = web_key(p.key, code);
        const int mods = web_mods(p.key.modifierFlags);
        _held[hid] = @[code, key];
        [self send:@"keydown" code:code key:key mods:mods repeat:NO];
        if (!is_modifier(p.key.keyCode)) {           // the last key pressed repeats while it is held, as on a Mac
            [_repeat invalidate];
            __weak KeyRouter* me = self;
            _repeat = [NSTimer scheduledTimerWithTimeInterval:0.4 repeats:NO block:^(NSTimer*) {
                KeyRouter* s = me; if (!s) return;
                s->_repeat = [NSTimer scheduledTimerWithTimeInterval:0.05 repeats:YES block:^(NSTimer*) {
                    [me send:@"keydown" code:code key:key mods:mods repeat:YES];
                }];
            }];
            objc_setAssociatedObject(_repeat, "hid", hid, OBJC_ASSOCIATION_RETAIN);
        }
        return YES;
    }
    if (p.phase == UIPressPhaseEnded || p.phase == UIPressPhaseCancelled) {
        NSArray* h = _held[hid];
        if (!h) return NO;                           // its keydown went elsewhere: so does its keyup
        [_held removeObjectForKey:hid];
        if (_repeat && [objc_getAssociatedObject(_repeat, "hid") isEqual:hid]) { [_repeat invalidate]; _repeat = nil; }
        [self send:@"keyup" code:h[0] key:h[1] mods:web_mods(p.key.modifierFlags) repeat:NO];
        return YES;
    }
    return _held[hid] != nil;                        // Changed / Stationary of a key that is the router's
}
- (void)releaseAll {                                 // the app goes inactive: nothing stays held
    [_repeat invalidate]; _repeat = nil;
    for (NSNumber* hid in _held.allKeys) [self send:@"keyup" code:_held[hid][0] key:_held[hid][1] mods:0 repeat:NO];
    [_held removeAllObjects];
}
@end
static KeyRouter* g_keys = [KeyRouter new];

@interface RS7App : UIApplication
@end
@implementation RS7App
- (void)sendEvent:(UIEvent*)e {
    if ([e isKindOfClass:UIPressesEvent.class]) {
        BOOL any = NO, all = YES;
        for (UIPress* p in ((UIPressesEvent*)e).allPresses) {
            if (p.phase == UIPressPhaseStationary) continue;
            if ([g_keys handle:p]) any = YES; else all = NO;
        }
        if (any && all) return;                      // the router's alone; otherwise UIKit gets the rest as well
    }
    [super sendEvent:e];
}
@end

@interface RootVC : UIViewController <UIDocumentPickerDelegate, UIScrollViewDelegate, WKNavigationDelegate>
@property(strong) UILabel* label;
@property(strong) UIButton* importButton;
@property(strong) WKWebView* web;
@end

@implementation RootVC
- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.blackColor;
    self.label = [UILabel new];
    self.label.numberOfLines = 0;
    self.label.textColor = UIColor.whiteColor;
    self.label.textAlignment = NSTextAlignmentCenter;
    self.label.translatesAutoresizingMaskIntoConstraints = NO;
    [self.view addSubview:self.label];
    self.importButton = [UIButton buttonWithType:UIButtonTypeSystem];
    [self.importButton setTitle:@"Import ROMs..." forState:UIControlStateNormal];
    self.importButton.titleLabel.font = [UIFont systemFontOfSize:22];
    self.importButton.translatesAutoresizingMaskIntoConstraints = NO;
    [self.importButton addTarget:self action:@selector(importRoms) forControlEvents:UIControlEventTouchUpInside];
    [self.view addSubview:self.importButton];
    [NSLayoutConstraint activateConstraints:@[
        [self.label.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
        [self.label.centerYAnchor constraintEqualToAnchor:self.view.centerYAnchor],
        [self.label.widthAnchor constraintEqualToAnchor:self.view.widthAnchor multiplier:0.7],
        [self.importButton.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
        [self.importButton.topAnchor constraintEqualToAnchor:self.label.bottomAnchor constant:24],
    ]];
    [self start];
}

- (BOOL)prefersStatusBarHidden { return YES; }
- (BOOL)prefersHomeIndicatorAutoHidden { return YES; }

- (void)start {
    if (!roms_present()) {
        self.label.text = @"RS7000 needs your ROM images: the 4 MB flash (IC37 + IC79), the 2 MB style ROM (IC93) and the "
                           "16 MB wave image. Pick all three (any names; they are told apart by size), or copy them into "
                           "this app's folder in Files as real.bin, ic93_style.bin and wave.bin.";
        self.importButton.hidden = NO;
        return;
    }
    self.importButton.hidden = YES;
    self.label.text = @"Booting...";
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
        NSString* html_path = [NSBundle.mainBundle pathForResource:@"rs7000_panel" ofType:@"html"];
        const std::vector<uint8_t> html = slurp(html_path);
        std::vector<uint8_t> flash = slurp(doc(@"flash_state.bin"));
        if (flash.size() != 4u << 20) flash = slurp(doc(@"real.bin"));
        NSString* card = doc(@"Card");                       // the SmartMedia card, as a folder in Files
        [NSFileManager.defaultManager createDirectoryAtPath:card withIntermediateDirectories:YES attributes:nil error:nil];
        auto engine = std::make_unique<rs7k::Engine>();
        std::string err;
        const bool ok = engine->init(std::move(flash), slurp(doc(@"ic93_style.bin")), slurp(doc(@"wave.bin")), slurp(doc(@"sram.bin")),
                                     std::string(html.begin(), html.end()), card.fileSystemRepresentation, &err);
        if (ok) diag([NSString stringWithFormat:@"card: %s", engine->card_report().c_str()]);
        if (ok) engine->preroll(5.0);
        rs7k::Engine* raw = ok ? engine.release() : nullptr;
        NSString* msg = [NSString stringWithUTF8String:err.c_str()];
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!raw) { self.label.text = [NSString stringWithFormat:@"Could not start: %@", msg]; return; }
            [self running:raw];
        });
    });
}

- (void)running:(rs7k::Engine*)engine {
    g_engine.reset(engine);
    NSString* why = nil;
    if (!audio_start(&why)) { self.label.text = [NSString stringWithFormat:@"Audio: %@", why]; return; }
    midi_start();
    WKWebViewConfiguration* cfg = [WKWebViewConfiguration new];
    // No text selection, loupe or callout: a double tap and hold on a key otherwise brings up WebKit's magnifier (the
    // page's user-select: none does not stop it).  Text fields still take typing.
    if (@available(iOS 14.5, *)) cfg.preferences.textInteractionEnabled = NO;
    // The panel is an instrument, not a document: no pinch or double-tap zoom, no selection callouts.
    NSString* nozoom = @"document.addEventListener('gesturestart', e => e.preventDefault(), {passive: false});"
                        "document.addEventListener('gesturechange', e => e.preventDefault(), {passive: false});"
                        "document.addEventListener('dblclick', e => e.preventDefault(), {passive: false});";
    [cfg.userContentController addUserScript:[[WKUserScript alloc] initWithSource:nozoom injectionTime:WKUserScriptInjectionTimeAtDocumentStart forMainFrameOnly:YES]];
    [cfg.userContentController addScriptMessageHandler:g_keys name:@"rs7kfocus"];
    [cfg.userContentController addUserScript:[[WKUserScript alloc] initWithSource:KeyRouter.pageScript injectionTime:WKUserScriptInjectionTimeAtDocumentStart forMainFrameOnly:YES]];
    self.web = [[WKWebView alloc] initWithFrame:self.view.bounds configuration:cfg];
    self.web.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    self.web.scrollView.scrollEnabled = NO;
    self.web.scrollView.bounces = NO;
    self.web.scrollView.minimumZoomScale = 1;
    self.web.scrollView.maximumZoomScale = 1;
    self.web.scrollView.pinchGestureRecognizer.enabled = NO;
    self.web.scrollView.delegate = self;
    self.web.backgroundColor = UIColor.blackColor;
    self.web.opaque = NO;
    if (@available(iOS 16.4, *)) self.web.inspectable = YES;
    self.web.navigationDelegate = self;
    [self.view addSubview:self.web];
    g_keys.web = self.web;
    const unsigned port = g_engine->panel_port();
    [self.web loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:[NSString stringWithFormat:@"http://127.0.0.1:%u/", port]]]];
    diag([NSString stringWithFormat:@"running: panel on port %u", port]);
    [NSTimer scheduledTimerWithTimeInterval:5 repeats:YES block:^(NSTimer*) {
        auto& st = g_engine->stats;
        diag([NSString stringWithFormat:@"stats: callbacks %llu, over budget %llu, worst %u us (service %u us), last %u us, midi %llu bytes (%llu dropped)",
              (unsigned long long)st.callbacks.load(), (unsigned long long)st.over_budget.load(), st.worst_us.exchange(0),
              st.worst_service_us.exchange(0), st.last_us.load(), (unsigned long long)st.midi_bytes.load(), (unsigned long long)st.midi_dropped.load()]);
    }];
    [NSTimer scheduledTimerWithTimeInterval:300 repeats:YES block:^(NSTimer*) { save_state(); }];
}

- (UIView*)viewForZoomingInScrollView:(UIScrollView*)sv { return nil; }   // nothing to zoom

// ---- hardware keyboard ----------------------------------------------------------------------------------------------
// The web view takes first responder when the page has loaded and whenever the app becomes active, so a tap on a
// text field still brings up the keyboard.  The keys themselves are KeyRouter's (above): see there.
- (void)webView:(WKWebView*)wv didFinishNavigation:(WKNavigation*)nav { [wv becomeFirstResponder]; }
- (void)focusWeb { [self.web becomeFirstResponder]; }

- (void)importRoms {
    UIDocumentPickerViewController* p = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:@[UTTypeData] asCopy:YES];
    p.allowsMultipleSelection = YES;
    p.delegate = self;
    [self presentViewController:p animated:YES completion:nil];
}

- (void)documentPicker:(UIDocumentPickerViewController*)c didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
    NSFileManager* fm = NSFileManager.defaultManager;
    NSMutableArray* unknown = [NSMutableArray array];
    for (NSURL* u in urls) {
        NSNumber* size = nil;
        [u getResourceValue:&size forKey:NSURLFileSizeKey error:nil];
        NSString* name = size.unsignedLongLongValue == (4ull << 20) ? @"real.bin"
                       : size.unsignedLongLongValue == (2ull << 20) ? @"ic93_style.bin"
                       : size.unsignedLongLongValue == (16ull << 20) ? @"wave.bin" : nil;
        if (!name) { [unknown addObject:u.lastPathComponent]; continue; }
        [fm removeItemAtPath:doc(name) error:nil];
        [fm copyItemAtURL:u toURL:[NSURL fileURLWithPath:doc(name)] error:nil];
    }
    [self start];
    if (unknown.count && !roms_present())
        self.label.text = [self.label.text stringByAppendingFormat:@"\n\nNot recognised (wrong size): %@", [unknown componentsJoinedByString:@", "]];
}
@end

@interface AppDelegate : UIResponder <UIApplicationDelegate>
@property(strong, nonatomic) UIWindow* window;
@end

@implementation AppDelegate
- (BOOL)application:(UIApplication*)app didFinishLaunchingWithOptions:(NSDictionary*)opts {
    self.window = [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];
    self.window.rootViewController = [RootVC new];
    [self.window makeKeyAndVisible];
    app.idleTimerDisabled = YES;
    diag(@"launched");
    return YES;
}
- (void)applicationDidBecomeActive:(UIApplication*)app {           // the keyboard goes to the panel again
    if ([self.window.rootViewController respondsToSelector:@selector(focusWeb)]) [(RootVC*)self.window.rootViewController focusWeb];
}
- (void)applicationWillResignActive:(UIApplication*)app { [g_keys releaseAll]; }
- (void)applicationDidEnterBackground:(UIApplication*)app { save_state(); }
- (void)applicationWillTerminate:(UIApplication*)app { save_state(); }
@end

int main(int argc, char* argv[]) {
    @autoreleasepool { return UIApplicationMain(argc, argv, NSStringFromClass([RS7App class]), NSStringFromClass([AppDelegate class])); }
}
