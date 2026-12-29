// The crash log's text: nothing personal survives, the report says where the game stopped, the issue link fits, the
// folder keeps the newest 20, and the launcher option is on unless turned off.
//   clang -fobjc-arc -framework AppKit recomp/tests/crash_log_test.m -o <dir>/crash_log_test && <dir>/crash_log_test
// CRASHLOG_TEST_RELAY=<address> (crash_relay_test.mjs --serve) also sends one report there, as the window does.
// CRASHLOG_TEST_DIR=<dir> puts its files there (default: the temporary folder); CRASHLOG_SHOT=<png> draws the window.
#define CRASHLOG_GAME @"Test Game"
#define CRASHLOG_REPO @"owner/test-game"
#define CRASHLOG_OPTIONS @[@"resolution", @"frameRate"]
#define CRASHLOG_ID @"dungeon-siege"
#define CRASHLOG_NO_HOST
#include "../host/crash_log.m"

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main(void)
{
    @autoreleasepool {
        /* invented values stand in for the player's: home, account, full name, computer name */
        NSString *t = crashlog_scrub_as(@"open /Users/mpatel/Games/X/game-files/a.dat by mpatel (Mira Patel) on Miras-MacBook-Pro.local / Miras-MacBook-Pro\n"
                                        "join 192.168.1.20:2300 and 10.0.0.7, local 127.0.0.1; drive /Volumes/Mira's Disk/Games/x; mail mira@example.com\n"
                                        "en0 a4:83:e7:12:34:56 id 1B4E28BA-2FA1-11D2-883F-0016D3CCA427; other /Users/guest/x; metal mpatelx",
                                        @"/Users/mpatel", @"mpatel", @"Mira Patel", @"Miras-MacBook-Pro.local");
        for (NSString *bad in @[@"mpatel ", @"/Users/mpatel", @"Mira Patel", @"Miras-MacBook", @"192.168.1.20", @"10.0.0.7", @"Mira's Disk", @"mira@example.com",
                                @"a4:83:e7", @"1B4E28BA", @"/Users/guest"]) {
            if ([t containsString:bad]) { fprintf(stderr, "FAIL: \"%s\" survived:\n%s\n", bad.UTF8String, t.UTF8String); fails++; }
        }
        CHECK([t containsString:@"~/…/a.dat"] && [t containsString:@"127.0.0.1"] && [t containsString:@"mpatelx"]);   /* whole words only */
        t = crashlog_scrub_as(@"save C:\\Users\\player\\Documents\\Dungeon Siege\\Save\\Mira the Bold.dssave and /x/Sir Patel.dsparty, Mira alone, MIRAS-MACBOOK-P\n"
                               "fe80::1c2b:3aff:fe4d:1 and 2001:db8:0:1:2:3:4:5 at 10:00:00, std::string, Thread 0::  queue\n"
                               "/Users/mpatel/My Secret Clients/Acme/run.log then (/Volumes/Backup/Private Stuff/deep/b.dat) in /opt/ds data/log and /opt/DS game/x",
                               @"/Users/mpatel", @"mpatel", @"Mira Patel", @"Miras-MacBook-Pro.local");
        for (NSString *bad in @[@"Mira", @"MIRAS", @"Bold", @"Patel", @"fe80", @"2001:db8", @"Secret", @"Acme", @"Private Stuff", @"Backup"])
            if ([t containsString:bad]) { fprintf(stderr, "FAIL: \"%s\" survived:\n%s\n", bad.UTF8String, t.UTF8String); fails++; }
        CHECK([t containsString:@"(saved game).dssave"] && [t containsString:@"at 10:00:00, std::string, Thread 0::  queue"] && [t containsString:@"~/…/run.log"]);
        crashlog_places = @[@[@"/opt/ds data", @"(data folder)"], @[@"/opt/DS game", @"(game folder)"]];
        CHECK([crashlog_scrub_as(@"/opt/ds data/log /opt/DS game/x", @"", @"", @"", @"") isEqualToString:@"(data folder)/log (game folder)/x"]);
        crashlog_places = nil;
        CHECK([crashlog_scrub_as(@"al and metal", @"/Users/al", @"al", @"", @"") isEqualToString:@"user and metal"]);   /* a short name, not inside words */

        /* a runtime report as crash.c writes it, with the real home and account in it: none of it reaches the text */
        NSString *home = NSHomeDirectory(), *me = NSUserName();
        NSString *full = [NSString stringWithFormat:@"Native - crash report\n2026-01-01 10:00:00 PST\n\nWHAT HAPPENED\n  The game's code stopped: access violation.\n"
            "  where: x86 0040a0b0 (Game.exe, in function 0040a000 +0xb0)\n  12 s after launch; 700 frames presented\n\nSYSTEM\n  build x; settings: DS_LOG_FILE=%@/Games/T/t.log\n\n"
            "FAILED CODE (the instruction that failed, before any handler ran)\n  at f_0040a000+0x74 (game code: function 0040a000, Game.exe)\n  write of x86 address 00000002\n  called from:\n    f_00401000+0x8 (game code: function 00401000, Game.exe)\n\n"
            "GAME REGISTERS (x86, thread that failed)\n  eax 00000001\n\n"
            "THREADS (the one that failed or is stuck is usually the game main thread)\n  [macOS UI thread]\n    running\n      mach_msg+0x18\n"
            "  [game main thread]\n    Windows thread id 0x100 (this thread wrote the report)\n    running\n"
            "      f_0040a000                    game code: function 0040a000 (Game.exe)\n      f_00401000                    game code: function 00401000 (Game.exe)\n"
            "    last Windows calls (oldest first):\n      Sleep x3\n\n"
            "LOCKS HELD (and the code that took each level, outermost first)\n  critical section 0262e648: held 555 deep by Windows thread 0x100\n    1: x86 00443c1f (Game.exe, in function 00443c18 +0x7), frame 12; maybe from 00584f56\n    (and 11 more the same, frames 13 to 23)\n    (levels above 12 not recorded)\n\n"
            "ERRORS SWALLOWED (caught by the game's own handlers, which carried on)\n  error c0000005 in f_00405000+0x10 (game code: function 00405000, Game.exe); 2 times, frames 3 to 9, game main thread\n    carried on at x86 00406e2d; the last was a read of x86 address 01300000; critical section 0262e648 was held (2 deep)\n\nLOADED GAME CODE\n  00400000  Game.exe\n\nHOST ADDRESSES (load address 0x1, slide 0)\n  failed code: 0x10 0x20\n\n"
            "LOG (end of %@/Games/T/t.log)\nopened %@/Games/T/save by %@\nlast line\n",
            home, home, home, me];
        full = [full stringByReplacingOccurrencesOfString:@"  where: x86 0040a0b0 (Game.exe, in function 0040a000 +0xb0)\n"
                                               withString:@"  failed in: f_0040a000+0x74 (game code: function 0040a000, Game.exe), write of x86 address 00000002\n"];
        full = [full stringByReplacingOccurrencesOfString:@"/Games/T/t.log\n\nFAILED" withString:@"/Games/T/t.log DS_COMPUTERNAME=MIRA DS_USERNAME=Mira DS_ARGS=ip=1 DS_MODS=a b.dsres,c.dsres DS_EXPANSION=1\n\nFAILED"];
        NSArray *both = crashlog_report(@"abc1234", @"resolution 1920x1080", @"Test Game stopped unexpectedly.", full, nil, nil);
        NSString *text = both[0], *start = both[1];
        CHECK([text containsString:@"  critical section 0262e648: held 555 deep by Windows thread 0x100\n    1: x86 00443c1f (Game.exe, in function 00443c18 +0x7), frame 12; maybe from 00584f56"]);
        CHECK([text containsString:@"  error c0000005 in f_00405000+0x10 (game code: function 00405000, Game.exe); 2 times, frames 3 to 9, game main thread\n    carried on at x86 00406e2d; the last was a read of x86 address 01300000; critical section 0262e648 was held (2 deep)"]);
        CHECK(![text containsString:home] && ![text containsString:[@"/Users/" stringByAppendingString:me]]);
        CHECK(me.length < 3 || [text rangeOfString:crashlog_word(me) options:NSRegularExpressionSearch].location == NSNotFound);
        for (NSString *no in @[@"DS_LOG_FILE", @"DS_COMPUTERNAME", @"DS_USERNAME", @"MIRA", @"Mira", @"DS_ARGS", @"PST"]) CHECK(![text containsString:no]);
        CHECK([text containsString:@" settings: DS_MODS=a b.dsres,c.dsres DS_EXPANSION=1"]);
        for (NSString *yes in @[@"access violation", @"failed in: f_0040a000+0x74", @"FAILED CODE", @"called from:", @"GAME REGISTERS", @"[macOS UI thread]", @"Sleep x3", @"LOADED GAME CODE",
                                @"failed code: 0x10 0x20", @"Session log (last lines):", @"last line", @"Options: resolution 1920x1080", @"macOS: ", @"Mac: ", @"Build: abc1234"])
            if (![text containsString:yes]) { fprintf(stderr, "FAIL: no \"%s\" in the report\n", yes.UTF8String); fails++; }
        CHECK([text componentsSeparatedByString:@"access violation"].count == 2 && [start containsString:@"write of x86 address 00000002"] && start.length < text.length);
        CHECK([crashlog_signature(text) isEqualToString:@"f_0040a000 write"] && [crashlog_signature(@"nothing") isEqualToString:@""]);
        CHECK([crashlog_title(@"x", text) isEqualToString:@"Test Game: crash in f_0040a000 write"]);
        CHECK([crashlog_title(@"x", @"  It stopped.") isEqualToString:@"Crash: Test Game: It stopped."]);
        NSDictionary *pay = [NSJSONSerialization JSONObjectWithData:crashlog_payload(@"T", text, [NSString stringWithFormat:@"in %@/x, mail a@b.co", home]) options:0 error:nil];
        CHECK([pay[@"report"] isEqualToString:text] && [pay[@"signature"] isEqualToString:@"f_0040a000 write"] && [pay[@"note"] isEqualToString:@"in ~/x, mail (e-mail)"] && pay.count == 5);

        /* a report macOS writes (.ips): Apple's layout, every section; the image UUIDs kept, the home folder not */
        {
            NSString *dir = [(getenv("CRASHLOG_TEST_DIR") ? @(getenv("CRASHLOG_TEST_DIR")) : NSTemporaryDirectory()) stringByAppendingPathComponent:[NSUUID UUID].UUIDString];
            [NSFileManager.defaultManager createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
            NSString *ips = [dir stringByAppendingPathComponent:@"Game-2026-01-01-000000.ips"];
            NSMutableArray *frames = [NSMutableArray array]; for (int k = 0; k < 30; k++) [frames addObject:@{@"imageOffset": @(4096 + k), @"symbol": k == 2 ? [@"" stringByPaddingToLength:300 withString:@"long_cpp_name" startingAtIndex:0] : [NSString stringWithFormat:@"fn%d", k], @"symbolLocation": @(k), @"imageIndex": @(k % 2)}];
            NSDictionary *body = @{@"procName": @"Game", @"pid": @4242, @"procPath": [home stringByAppendingPathComponent:@"Games/Game.app/Contents/MacOS/Game"], @"cpuType": @"ARM-64",
                                   @"parentProc": @"launchd", @"parentPid": @1, @"captureTime": @"2026-01-01 00:00:00.0000 +0000", @"modelCode": @"Mac14,6",
                                   @"osVersion": @{@"train": @"macOS 27.3", @"build": @"26C5047e"}, @"crashReporterKey": @"SECRET-MACHINE-KEY",
                                   @"exception": @{@"type": @"EXC_BAD_ACCESS", @"signal": @"SIGSEGV", @"codes": @"0x0000000000000001, 0x0000000000000000", @"subtype": @"KERN_INVALID_ADDRESS at 0x0"},
                                   @"termination": @{@"namespace": @"SIGNAL", @"code": @11, @"indicator": @"Segmentation fault: 11"}, @"faultingThread": @1,
                                   @"threads": @[@{@"queue": @"com.apple.main-thread", @"frames": @[frames[0]]},
                                                 @{@"triggered": @YES, @"frames": frames, @"threadState": @{@"x": @[@{@"value": @1}, @{@"value": @2}, @{@"value": @3}, @{@"value": @4}, @{@"value": @5}],
                                                     @"fp": @{@"value": @16}, @"lr": @{@"value": @17}, @"sp": @{@"value": @18}, @"pc": @{@"value": @19}, @"cpsr": @{@"value": @20}, @"far": @{@"value": @0}, @"esr": @{@"value": @0x92000006, @"description": @"(Data Abort) byte read"}}}],
                                   @"usedImages": @[@{@"base": @4294967296, @"size": @65536, @"uuid": @"1b4e28ba-2fa1-11d2-883f-0016d3cca427", @"name": @"Game", @"path": [home stringByAppendingPathComponent:@"Games/Game.app/Contents/MacOS/Game"]},
                                                    @{@"base": @6442450944, @"size": @4096, @"uuid": @"0e6b2b51-0000-0000-0000-000000000000", @"name": @"libsystem_kernel.dylib", @"path": @"/usr/lib/system/libsystem_kernel.dylib"}]};
            NSString *json = [[NSString alloc] initWithData:[NSJSONSerialization dataWithJSONObject:body options:0 error:nil] encoding:NSUTF8StringEncoding];
            [[@"{\"app_name\":\"Game\"}\n" stringByAppendingString:json] writeToFile:ips atomically:YES encoding:NSUTF8StringEncoding error:nil];
            NSArray *apple = crashlog_apple_text(ips, @"abc1234");
            CHECK(apple.count == 2 && ![apple[0] containsString:@"+0000"]);
            NSArray *r = crashlog_report(@"abc1234", @"window", @"Test Game stopped unexpectedly.", nil, apple, @[@"last log line"]);
            NSString *t = r[0], *st = r[1];
            for (NSString *sec in @[@"Process:", @"Path:", @"Identifier:", @"Version:", @"Code Type:", @"Date/Time:", @"OS Version:", @"Hardware Model:", @"Exception Type:",
                                    @"Exception Codes:", @"Termination Reason:", @"Triggered by Thread:", @"Thread 1 Crashed::", @"Thread 0::  Dispatch queue: com.apple.main-thread",
                                    @"Thread 1 crashed with ARM Thread State (64-bit):", @"pc: 0x0000000000000013", @"Binary Images:", @"<1b4e28ba-2fa1-11d2-883f-0016d3cca427>", @"last log line"])
                if (![t containsString:sec]) { fprintf(stderr, "FAIL: no \"%s\" in the report\n", sec.UTF8String); fails++; }
            CHECK(![t containsString:@"Crashed:::"] && [t containsString:@"29  libsystem_kernel.dylib"] && ![t containsString:@"SECRET-MACHINE-KEY"] && ![t containsString:home]);
            CHECK(![t containsString:[@"" stringByPaddingToLength:120 withString:@"long_cpp_name" startingAtIndex:0]]);   /* long symbols cut */
            CHECK([st containsString:@"Thread 1 Crashed::"] && ![st containsString:@"Binary Images:"] && st.length < t.length);
            NSURL *lu = crashlog_issue_url(@"Crash: x", st);
            CHECK(lu.absoluteString.length <= CRASHLOG_URL_MAX && [lu.absoluteString containsString:@"clipboard"]);
            [NSFileManager.defaultManager removeItemAtPath:dir error:nil];
        }

        /* the issue link: GitHub's limit kept, '+' and '&' escaped (a '+' would read as a space) */
        NSMutableString *big = [NSMutableString string]; for (int k = 0; k < 400; k++) [big appendString:@"  f_00401000 + 0x10 & more text here\n"];
        NSURL *u = crashlog_issue_url(@"Crash: a + b", big);
        CHECK(u && u.absoluteString.length <= CRASHLOG_URL_MAX && [u.absoluteString hasPrefix:@"https://github.com/owner/test-game/issues/new?labels=crash&title=Crash%3A%20a%20%2B%20b&body="]);
        CHECK([u.absoluteString containsString:@"%2B%200x10%20%26"] && [u.absoluteString containsString:@"cut%3A"]);

        /* the folder keeps the newest 20 */
        NSString *base = getenv("CRASHLOG_TEST_DIR") ? @(getenv("CRASHLOG_TEST_DIR")) : NSTemporaryDirectory();
        NSString *data = [base stringByAppendingPathComponent:[NSUUID UUID].UUIDString], *logs = [data stringByAppendingPathComponent:@"crash-logs"];
        [NSFileManager.defaultManager createDirectoryAtPath:logs withIntermediateDirectories:YES attributes:nil error:nil];
        for (int k = 0; k < 25; k++) [@"old" writeToFile:[logs stringByAppendingPathComponent:[NSString stringWithFormat:@"crash-2020-01-01_00-00-%02d.txt", k]] atomically:YES encoding:NSUTF8StringEncoding error:nil];
        NSString *saved = crashlog_save(text, data, @"crash");
        NSArray *left = [NSFileManager.defaultManager contentsOfDirectoryAtPath:logs error:nil];
        CHECK(saved && left.count == CRASHLOG_KEPT && [left containsObject:saved.lastPathComponent] && ![left containsObject:@"crash-2020-01-01_00-00-05.txt"]);

        /* the option: on with nothing stored, off when turned off */
        unsetenv("CRASH_LOG");
        CHECK(crashlog_pref_on(@{}) && crashlog_pref_on(@{CRASHLOG_KEY: @"on"}) && !crashlog_pref_on(@{CRASHLOG_KEY: @"off"}));
        [@{CRASHLOG_KEY: @"off"} writeToFile:[data stringByAppendingPathComponent:@"launcher.plist"] atomically:YES];
        CHECK(!crashlog_enabled(data));
        setenv("CRASH_LOG", "1", 1); CHECK(crashlog_enabled(data)); unsetenv("CRASH_LOG");

        if (getenv("CRASHLOG_SHOT")) {   /* the window, drawn off screen */
            [NSApplication sharedApplication];
            CrashLogPanel *p = [CrashLogPanel new]; NSWindow *w = crashlog_window(p, @"Test Game stopped unexpectedly.", text, saved);
            NSView *v = w.contentView.superview ?: w.contentView; NSBitmapImageRep *rep = [v bitmapImageRepForCachingDisplayInRect:v.bounds];
            [v cacheDisplayInRect:v.bounds toBitmapImageRep:rep];
            [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:@(getenv("CRASHLOG_SHOT")) atomically:YES];
        }
        {   /* the window: what is saved is what is shown, with the player's edits and words */
            [NSApplication sharedApplication]; CrashLogPanel *p = [CrashLogPanel new]; (void)crashlog_window(p, @"Test Game stopped unexpectedly.", text, saved);
            p.view.string = [text stringByReplacingOccurrencesOfString:@"last line" withString:@"(taken out)"]; p.note.stringValue = @"opening a chest";
            NSString *out = [data stringByAppendingPathComponent:@"export.txt"]; CHECK([p saveTo:[NSURL fileURLWithPath:out]]);
            NSString *x = [NSString stringWithContentsOfFile:out encoding:NSUTF8StringEncoding error:nil];
            CHECK([x containsString:@"(taken out)"] && ![x containsString:@"last line"] && [x hasSuffix:@"What I was doing: opening a chest\n"] && [x containsString:@"FAILED CODE"]);
            if (getenv("CRASHLOG_TEST_RELAY")) {   /* Send, through the service, to its stand-in for GitHub */
                p.view.string = [text stringByReplacingOccurrencesOfString:@"Test Game: crash report" withString:@"Dungeon Siege: crash report"];
                __block NSURL *page = nil; __block NSString *why = nil; __block BOOL done = NO;
                crashlog_post(crashlog_relay(), crashlog_payload(p.title, p.shown, p.note.stringValue), ^(NSURL *u, NSString *w) { page = u; why = w; done = YES; });
                for (int k = 0; k < 100 && !done; k++) [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
                CHECK(done && !page && [why containsString:@"didn't accept"]);   /* (this test's repository isn't the one it filed to: the page is refused) */
                done = NO; crashlog_post([NSURL URLWithString:@"http://127.0.0.1:9/"], [NSData data], ^(NSURL *u, NSString *w) { page = u; why = w; done = YES; });
                for (int k = 0; k < 100 && !done; k++) [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
                CHECK(done && !page && [why containsString:@"no connection"]);
            }
        }
        [NSFileManager.defaultManager removeItemAtPath:data error:nil];
    }
    @autoreleasepool {   /* Native and Nightly share CrashReports: each shows and marks only its own build's reports; a normal end isn't waited on */
        NSString *data = [(getenv("CRASHLOG_TEST_DIR") ? @(getenv("CRASHLOG_TEST_DIR")) : NSTemporaryDirectory()) stringByAppendingPathComponent:[NSUUID UUID].UUIDString];
        NSString *dir = [data stringByAppendingPathComponent:@"CrashReports"]; NSFileManager *fm = NSFileManager.defaultManager;
        CHECK([fm createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil]);
        NSString *(^report)(NSString *, NSString *) = ^NSString *(NSString *name, NSString *build) {
            NSString *p = [dir stringByAppendingPathComponent:name];
            [[NSString stringWithFormat:@"Native - crash report\n\nWHAT HAPPENED\n  The game's code stopped: access violation.\n\nSYSTEM\n  build %@; macOS 27\n", build]
                writeToFile:p atomically:YES encoding:NSUTF8StringEncoding error:nil];
            return p;
        };
        NSString *a = report(@"crash-2026-12-01_10-00-00.txt", @"aaa1111"), *b = report(@"crash-2026-12-02_10-00-00.txt", @"bbb2222");
        CHECK(crashlog_ours(a, @"aaa1111") && !crashlog_ours(a, @"bbb2222") && crashlog_ours(b, @"bbb2222"));
        [@"Native - crash report\nno system part\n" writeToFile:[dir stringByAppendingPathComponent:@"crash-old.txt"] atomically:YES encoding:NSUTF8StringEncoding error:nil];
        CHECK(crashlog_ours([dir stringByAppendingPathComponent:@"crash-old.txt"], @"aaa1111"));   /* (older reports: anyone's) */
        /* one app marking its report leaves the other's unshown (one shared name used to hide every older one) */
        CHECK(!crashlog_shown(dir, a.lastPathComponent) && !crashlog_shown(dir, b.lastPathComponent));
        crashlog_mark_shown(dir, b.lastPathComponent);
        CHECK(crashlog_shown(dir, b.lastPathComponent) && !crashlog_shown(dir, a.lastPathComponent));
        crashlog_mark_shown(dir, a.lastPathComponent); crashlog_mark_shown(dir, a.lastPathComponent);
        CHECK(crashlog_shown(dir, a.lastPathComponent) && crashlog_shown(dir, b.lastPathComponent) && crashlog_shown_lines(dir).count == 3);
        /* an older .last-shown (one name): everything up to it counts as shown */
        [@"crash-2026-12-01_10-00-00.txt" writeToFile:[dir stringByAppendingPathComponent:@".last-shown"] atomically:YES encoding:NSUTF8StringEncoding error:nil];
        CHECK(crashlog_shown(dir, a.lastPathComponent) && crashlog_shown(dir, @"crash-2026-11-30_10-00-00.txt") && !crashlog_shown(dir, b.lastPathComponent));
        crashlog_mark_shown(dir, b.lastPathComponent);
        CHECK(crashlog_shown(dir, b.lastPathComponent) && crashlog_shown(dir, @"crash-2026-11-30_10-00-00.txt") && !crashlog_shown(dir, @"crash-2026-12-03_10-00-00.txt"));
        /* the watcher: a normal end (the .exited mark) is not waited on, and another build's report is not this run's */
        for (NSString *f in [fm contentsOfDirectoryAtPath:dir error:nil]) [fm removeItemAtPath:[dir stringByAppendingPathComponent:f] error:nil];
        pid_t pid = 999999; NSString *mark = [dir stringByAppendingPathComponent:@".exited-999999"];
        [@"" writeToFile:mark atomically:YES encoding:NSUTF8StringEncoding error:nil];
        report(@"crash-2026-12-09_10-00-00.txt", @"other99");             /* the other app's, just written */
        setenv("CRASHLOG_WATCH_NO_WINDOW", "1", 1);
        NSDate *t0 = [NSDate date];
        crashlog_watch_report(pid, @"TestGame", [NSDate dateWithTimeIntervalSinceNow:-5], data, nil, @"aaa1111", @"");
        double took = -[t0 timeIntervalSinceNow];
        CHECK(took < 1.0);                                                  /* (it used to wait 20 s for a report from macOS) */
        CHECK(![fm fileExistsAtPath:mark] && !crashlog_shown(dir, @"crash-2026-12-09_10-00-00.txt"));
        CHECK(![fm fileExistsAtPath:[data stringByAppendingPathComponent:@"crash-logs"]] || ![[fm contentsOfDirectoryAtPath:[data stringByAppendingPathComponent:@"crash-logs"] error:nil] count]);
        unsetenv("CRASHLOG_WATCH_NO_WINDOW");
        [fm removeItemAtPath:data error:nil];
        printf("crash_log_test: shared CrashReports (own build only, shown list) and a normal end not waited on (%.2f s)\n", took);
    }
    if (fails) { fprintf(stderr, "%d failed\n", fails); return 1; }
    printf("crash_log_test: all passed\n");
    return 0;
}
