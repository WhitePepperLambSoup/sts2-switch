// Shell.mm -- the iOS app around the engine.
//
// The engine asks the app three things (tools/apply_engine_patches.py and FMOD), and
// for the two functions that start Godot's iOS plugins, of which there are none:
//
//   sts2_ios_hold          before it starts: the game data, Documents/sts2.pck. Until
//                          it is there, a page says how to put it there and waits.
//   sts2_ios_arguments     the command line and the environment, as GameActivity.java
//                          gives them on Android.
//   load_all_fmod_plugins  FMOD's library asks the app for its plugins. There are none.
//
// Everything of the player's is in Documents, which the Files app and a cable can
// reach (UIFileSharingEnabled): the game data, the saves (user:// is Documents),
// godot.log, and arguments.txt for tests (one argument a line).
//
// MIT license; see LICENSE.

#import <UIKit/UIKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static NSString *Docs(void) {
	return NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES).firstObject;
}

static NSString *PackPath(void) {
	return [Docs() stringByAppendingPathComponent:@"sts2.pck"];
}

// ---- the engine's plugins ---------------------------------------------------------

// Godot's export writes these into the Xcode project to start its iOS plugins
// (editor_export_platform_apple_embedded.cpp; platform/ios/api/api.cpp calls them). This
// app has none. C++ names, as api.h declares them.
void godot_apple_embedded_plugins_initialize() {}
void godot_apple_embedded_plugins_deinitialize() {}

// ---- FMOD -------------------------------------------------------------------------

// The library frees what this returns.
extern "C" __attribute__((visibility("default"), used)) unsigned int *load_all_fmod_plugins(void *p_context, int *r_count) {
	if (r_count) {
		*r_count = 0;
	}
	return nullptr;
}

// ---- the game data ----------------------------------------------------------------

// The size of a whole Godot pack, -1 for anything else. Whole means that the list of
// its files is where the header says: a copy still coming in is too short for that.
static long long PackSize(NSString *p_path) {
	FILE *f = fopen(p_path.fileSystemRepresentation, "rb");
	if (!f) {
		return -1;
	}
	long long result = -1;
	unsigned char head[40];
	struct stat st;
	if (fstat(fileno(f), &st) == 0 && fread(head, 1, sizeof(head), f) == sizeof(head) && memcmp(head, "GDPC", 4) == 0) {
		uint32_t version = 0, count = 0;
		uint64_t dir = 0;
		memcpy(&version, head + 4, 4);
		memcpy(&dir, head + 32, 8);
		if (version >= 3 && dir >= sizeof(head) && dir + 4 <= (uint64_t)st.st_size &&
				fseeko(f, (off_t)dir, SEEK_SET) == 0 && fread(&count, 4, 1, f) == 1 && count > 0 && count < 1000000) {
			result = st.st_size;
		}
	}
	fclose(f);
	return result;
}

static void NoBackup(NSString *p_path) {
	[[NSURL fileURLWithPath:p_path] setResourceValue:@YES forKey:NSURLIsExcludedFromBackupKey error:nil];
}

// A whole pack under another name, from the Files app or a cable, becomes sts2.pck.
static void AdoptOtherPack(void) {
	NSFileManager *fm = [NSFileManager defaultManager];
	for (NSString *name in [fm contentsOfDirectoryAtPath:Docs() error:nil]) {
		NSString *path = [Docs() stringByAppendingPathComponent:name];
		if ([name.pathExtension.lowercaseString isEqualToString:@"pck"] && ![name isEqualToString:@"sts2.pck"] && PackSize(path) > 100 * 1024 * 1024) {
			[fm moveItemAtPath:path toPath:PackPath() error:nil];
			return;
		}
	}
}

@interface STS2DataPage : UIViewController <UIDocumentPickerDelegate>
@property(copy, nonatomic) void (^start)(void);
@end

@implementation STS2DataPage {
	UILabel *_status;
	UIButton *_choose;
	NSTimer *_timer;
	long long _lastSize;
	BOOL _busy;
}

static UILabel *Label(NSString *p_text, CGFloat p_size, BOOL p_bold) {
	UILabel *l = [[UILabel alloc] init];
	l.text = p_text;
	l.numberOfLines = 0;
	l.textAlignment = NSTextAlignmentCenter;
	l.textColor = [UIColor colorWithWhite:0.92 alpha:1];
	l.font = p_bold ? [UIFont boldSystemFontOfSize:p_size] : [UIFont systemFontOfSize:p_size];
	return l;
}

- (void)viewDidLoad {
	[super viewDidLoad];
	self.view.backgroundColor = [UIColor colorWithRed:0.07 green:0.06 blue:0.08 alpha:1];

	UILabel *title = Label(@"杀戮尖塔 2", 34, YES);
	UILabel *body = Label(@"还缺游戏数据 sts2.pck（约 1.4 GB）。任选一种放进来：\n\n"
						   "• 点下面的按钮，在“文件”里选中它\n"
						   "• 在“文件” App 里把它拷进「我的 iPad › 杀戮尖塔2」\n"
						   "• 用数据线从电脑拷进这个 App 的文件夹\n\n"
						   "放好后会自动开始。\n\n"
						   "The game data sts2.pck is missing: pick it below, or copy it into this app's folder.",
			17, NO);
	_choose = [UIButton buttonWithType:UIButtonTypeSystem];
	[_choose setTitle:@"选择 sts2.pck…" forState:UIControlStateNormal];
	_choose.titleLabel.font = [UIFont boldSystemFontOfSize:22];
	[_choose addTarget:self action:@selector(choose) forControlEvents:UIControlEventTouchUpInside];
	_status = Label(@"", 15, NO);
	_status.textColor = [UIColor colorWithRed:0.95 green:0.75 blue:0.4 alpha:1];

	UIStackView *stack = [[UIStackView alloc] initWithArrangedSubviews:@[ title, body, _choose, _status ]];
	stack.axis = UILayoutConstraintAxisVertical;
	stack.alignment = UIStackViewAlignmentCenter;
	stack.spacing = 24;
	stack.translatesAutoresizingMaskIntoConstraints = NO;
	[self.view addSubview:stack];
	UILayoutGuide *margins = self.view.layoutMarginsGuide;
	[NSLayoutConstraint activateConstraints:@[
		[stack.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
		[stack.centerYAnchor constraintEqualToAnchor:self.view.centerYAnchor],
		[stack.widthAnchor constraintLessThanOrEqualToConstant:680],
		[stack.leadingAnchor constraintGreaterThanOrEqualToAnchor:margins.leadingAnchor],
		[stack.trailingAnchor constraintLessThanOrEqualToAnchor:margins.trailingAnchor],
	]];

	_lastSize = -2;
	_timer = [NSTimer scheduledTimerWithTimeInterval:1.0 target:self selector:@selector(look) userInfo:nil repeats:YES];
}

- (BOOL)prefersStatusBarHidden {
	return YES;
}

// Once a second: is it there, and has it stopped growing?
- (void)look {
	if (_busy) {
		return;
	}
	NSString *path = PackPath();
	if (![[NSFileManager defaultManager] fileExistsAtPath:path]) {
		AdoptOtherPack();
	}
	long long size = PackSize(path);
	if (size > 0 && size == _lastSize) {
		[self ready];
		return;
	}
	if (size < 0 && [[NSFileManager defaultManager] fileExistsAtPath:path]) {
		_status.text = @"sts2.pck 还没拷完，或者不是游戏数据…";
	}
	_lastSize = size;
}

- (void)ready {
	[_timer invalidate];
	_timer = nil;
	_busy = YES;
	NoBackup(PackPath());
	_status.text = @"正在启动…";
	void (^start)(void) = self.start;
	self.start = nil;
	dispatch_async(dispatch_get_main_queue(), ^{
		if (start) {
			start();
		}
	});
}

- (void)choose {
	UIDocumentPickerViewController *picker = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:@[ UTTypeItem ] asCopy:YES];
	picker.delegate = self;
	picker.allowsMultipleSelection = NO;
	[self presentViewController:picker animated:YES completion:nil];
}

// The picker has made a copy in the app's own tmp folder: moving it is quick.
- (void)documentPicker:(UIDocumentPickerViewController *)controller didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls {
	NSURL *url = urls.firstObject;
	if (!url) {
		return;
	}
	_busy = YES;
	_choose.enabled = NO;
	_status.text = @"正在检查…";
	dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
		NSFileManager *fm = [NSFileManager defaultManager];
		BOOL ok = PackSize(url.path) > 0;
		if (ok) {
			[fm removeItemAtPath:PackPath() error:nil];
			ok = [fm moveItemAtPath:url.path toPath:PackPath() error:nil] || [fm copyItemAtPath:url.path toPath:PackPath() error:nil];
		}
		[fm removeItemAtURL:url error:nil];
		dispatch_async(dispatch_get_main_queue(), ^{
			self->_choose.enabled = YES;
			if (ok && PackSize(PackPath()) > 0) {
				[self ready];
			} else {
				self->_busy = NO;
				self->_status.text = @"这个文件不是游戏数据 sts2.pck。";
			}
		});
	});
}

@end

extern "C" bool sts2_ios_hold(UIWindow *p_window, void (^p_start)(void)) {
	NSFileManager *fm = [NSFileManager defaultManager];
	// The engine reads override.cfg from beside the game data.
	NSString *cfg = [[NSBundle mainBundle] pathForResource:@"override" ofType:@"cfg"];
	NSString *to = [Docs() stringByAppendingPathComponent:@"override.cfg"];
	if (cfg) {
		[fm removeItemAtPath:to error:nil];
		[fm copyItemAtPath:cfg toPath:to error:nil];
	}

	if (![fm fileExistsAtPath:PackPath()]) {
		AdoptOtherPack();
	}
	if (PackSize(PackPath()) > 0) {
		NoBackup(PackPath());
		return false;
	}

	STS2DataPage *page = [[STS2DataPage alloc] init];
	page.start = p_start;
	p_window.rootViewController = page;
	[p_window makeKeyAndVisible];
	return true;
}

// ---- the command line -------------------------------------------------------------

extern "C" int sts2_ios_arguments(int p_argc, char **r_args, int p_room) {
	NSString *docs = Docs();

	// What the game code reads (patches/STS2Switch), as on Android.
	setenv("STS2_IOS", "1", 1);
	setenv("STS2_GPU_PARTICLES", "1", 1);
	setenv("DOTNET_gcServer", "0", 1);
	setenv("DOTNET_gcConcurrent", "0", 1);
	setenv("DOTNET_GCgen0size", "4000000", 1); // hexadecimal, as all GC numbers
	setenv("DOTNET_GCHeapHardLimit", "40000000", 1);
	setenv("DOTNET_SYSTEM_GLOBALIZATION_INVARIANT", "1", 1);
	setenv("DOTNET_SYSTEM_GLOBALIZATION_PREDEFINED_CULTURES_ONLY", "0", 1);
	setenv("DOTNET_SYSTEM_TIMEZONE_INVARIANT", "1", 1);

	// For LanPatches.cs: what others on the network see, and a number that differs from
	// device to device (the same hash as GameActivity.java).
	NSString *name = [UIDevice currentDevice].name;
	setenv("STS2_PLAYER_NAME", name.length ? name.UTF8String : "iPad", 1);
	NSString *vendor = [UIDevice currentDevice].identifierForVendor.UUIDString ?: @"";
	NSString *seed = [@"sts2" stringByAppendingString:vendor]; // held: UTF8String points into it
	uint64_t hash = 1469598103934665603ULL;
	for (const char *c = seed.UTF8String; *c; c++) {
		hash = (hash ^ (uint64_t)(int64_t)(signed char)*c) * 1099511628211ULL;
	}
	char number[32];
	snprintf(number, sizeof(number), "%llu", (unsigned long long)(hash >> 1));
	setenv("STS2_DEVICE", number, 1);

	NSMutableArray<NSString *> *more = [NSMutableArray arrayWithArray:@[
		@"--rendering-method", @"mobile",
		@"--rendering-driver", @"metal",
		@"--log-file", [docs stringByAppendingPathComponent:@"godot.log"],
		@"--main-pack", PackPath(),
	]];
	NSString *extra = [NSString stringWithContentsOfFile:[docs stringByAppendingPathComponent:@"arguments.txt"] encoding:NSUTF8StringEncoding error:nil];
	for (NSString *line in [extra componentsSeparatedByCharactersInSet:[NSCharacterSet newlineCharacterSet]]) {
		NSString *a = [line stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
		if (a.length) {
			[more addObject:a];
		}
	}
	for (NSString *a in more) {
		if (p_argc >= p_room) {
			break;
		}
		r_args[p_argc++] = strdup(a.UTF8String);
	}
	return p_argc;
}
