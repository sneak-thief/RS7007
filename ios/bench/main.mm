// RS7k Bench: on launch, renders each session listed in Documents/bench.txt through machine_render on a
// user-interactive thread and appends the results to Documents/rs7k_bench.txt (and stderr).  bench.txt holds one
// machine_render command line per line, with file names relative to Documents, e.g.
//   real.bin ic93_style.bin wave.bin 14 128 out.wav --midi-file groove_args.txt
#import <UIKit/UIKit.h>
#include <pthread.h>
#include <sys/sysctl.h>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

int machine_render_main(int argc, char** argv);

static UILabel* g_label;

static void set_status(NSString* s) {
    dispatch_async(dispatch_get_main_queue(), ^{ g_label.text = s; });
}

static void run_bench() {
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    NSString* docs = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES).firstObject;
    chdir(docs.fileSystemRepresentation);
    std::ifstream list("bench.txt");
    if (!list) { set_status(@"no Documents/bench.txt"); std::fprintf(stderr, "RS7K: no bench.txt in %s\n", docs.UTF8String); return; }
    FILE* out = std::freopen("rs7k_bench.txt", "a", stdout);
    (void)out;
    char model[64] = {}; size_t ml = sizeof model; sysctlbyname("hw.machine", model, &ml, nullptr, 0);
    std::printf("=== RS7K bench start (%s, %s) ===\n", model, [[NSDate date] description].UTF8String);
    std::fflush(stdout);
    std::string line;
    int n = 0;
    while (std::getline(list, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ss(line);
        std::vector<std::string> args{"machine_render"};
        for (std::string a; ss >> a;) args.push_back(a);
        std::vector<char*> argv;
        for (auto& a : args) argv.push_back(&a[0]);
        set_status([NSString stringWithFormat:@"running %d: %s", ++n, line.c_str()]);
        std::printf("> %s\n", line.c_str());
        std::fflush(stdout);
        machine_render_main(int(argv.size()), argv.data());
        std::fflush(stdout);
    }
    std::printf("=== RS7K bench done ===\n");
    std::fflush(stdout);
    std::fprintf(stderr, "RS7K: bench done\n");
    set_status(@"done: Documents/rs7k_bench.txt");
}

@interface AppDelegate : UIResponder <UIApplicationDelegate>
@property(strong, nonatomic) UIWindow* window;
@end

@implementation AppDelegate
- (BOOL)application:(UIApplication*)app didFinishLaunchingWithOptions:(NSDictionary*)opts {
    self.window = [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];
    UIViewController* vc = [UIViewController new];
    g_label = [[UILabel alloc] initWithFrame:CGRectInset(self.window.bounds, 20, 100)];
    g_label.numberOfLines = 0;
    g_label.textColor = UIColor.labelColor;
    g_label.text = @"RS7k Bench starting";
    vc.view.backgroundColor = UIColor.systemBackgroundColor;
    [vc.view addSubview:g_label];
    self.window.rootViewController = vc;
    [self.window makeKeyAndVisible];
    app.idleTimerDisabled = YES;
    std::fprintf(stderr, "RS7K: launched\n");
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{ run_bench(); });
    return YES;
}
@end

int main(int argc, char* argv[]) {
    @autoreleasepool { return UIApplicationMain(argc, argv, nil, NSStringFromClass([AppDelegate class])); }
}
