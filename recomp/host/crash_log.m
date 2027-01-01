/* The crash log (launcher option "Keep a crash log", on unless the player turns it off).
 *
 * When the game stops unexpectedly the runtime writes its full report (runtime/win32/crash.c, <data>/CrashReports). This
 * file takes the player out of it, adds the report macOS wrote (when the program died on a signal) and the end of the
 * session log, saves the text in <data>/crash-logs (the newest 20 kept) and shows it with Save full report, Copy, Show
 * the file, Close and Send report. The window shows exactly what is saved or sent, and the player can edit it first.
 * Taken out: the home, game and data folders, other folder names, saved game names, the account and full name, the
 * computer's name, drive names, e-mail, network and hardware addresses, and the settings that hold any of those.
 * Nothing leaves the Mac by itself: Send report posts the text to the project's report service (recomp/crash-relay),
 * which files a GitHub issue. With no service set, or none reached, it opens the GitHub issue page instead.
 *
 * Included by host/main.m after its show_report_alert_plain (the notice from before the crash log, kept for when the
 * option is off), with these defined:
 *   CRASHLOG_GAME     @"Game Name"                       the game, as the report and the window name it
 *   CRASHLOG_REPO     @"owner/repository"                where Send report files the report (GitHub issues)
 *   CRASHLOG_RELAY    @"https://..."                    the report service (empty: the GitHub page)
 *   CRASHLOG_ID       @"game-name"                       this game's name there (GAMES in recomp/crash-relay/worker.js)
 *   CRASHLOG_OPTIONS  @[@"resolution", @"frameRate"...]  launcher.plist keys worth naming (display options only)
 * CRASHLOG_NO_HOST leaves out the parts that need the host (tests). */
#import <AppKit/AppKit.h>
#include <sys/sysctl.h>
#include <unistd.h>
#include <spawn.h>
#include <fcntl.h>
#include <sys/event.h>
#include <mach-o/dyld.h>
#include "crash_log.h"
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"   /* (each host uses some of these) */

#ifndef CRASHLOG_GAME
#error "define CRASHLOG_GAME before including crash_log.m"
#endif
#ifndef CRASHLOG_REPO
#error "define CRASHLOG_REPO before including crash_log.m"
#endif
#ifndef CRASHLOG_RELAY          /* the address of the project's report service (recomp/crash-relay); empty: the GitHub page instead */
#define CRASHLOG_RELAY @""
#endif
#ifndef CRASHLOG_ID             /* this game's name there */
#define CRASHLOG_ID @""
#endif
#ifndef CRASHLOG_OPTIONS
#define CRASHLOG_OPTIONS @[]
#endif
#ifndef DS_BUILD
#define DS_BUILD "dev"
#endif

#define CRASHLOG_NOTE @"Personal details are removed from this report: names, folders, saved game names, network addresses."
enum { CRASHLOG_KEPT = 20, CRASHLOG_LOG_LINES = 150, CRASHLOG_URL_MAX = 7600 };

static NSString *crashlog_sysctl(const char *name)
{
    size_t n = 0; if (sysctlbyname(name, 0, &n, 0, 0) || !n) return @"?";
    char *b = calloc(1, n + 1); if (sysctlbyname(name, b, &n, 0, 0)) { free(b); return @"?"; }
    NSString *s = @(b) ?: @"?"; free(b); return s;
}

static void crashlog_sub(NSMutableString *s, NSString *pattern, NSString *with, NSRegularExpressionOptions opt)
{
    NSRegularExpression *re = [NSRegularExpression regularExpressionWithPattern:pattern options:opt error:nil];
    if (re) [re replaceMatchesInString:s options:0 range:NSMakeRange(0, s.length) withTemplate:with];
}
static NSString *crashlog_word(NSString *w) { return [NSString stringWithFormat:@"(?<![A-Za-z0-9])%@(?![A-Za-z0-9])", [NSRegularExpression escapedPatternForString:w]]; }

/* Folders the player chose, named for what they are: @[@[path, label]...], set before a report is written (crashlog_places_set). */
static NSArray<NSArray<NSString *> *> *crashlog_places;
/* Everything that could say who or where the player is, replaced. The parameters are the real values (crashlog_scrub). */
static NSString *crashlog_scrub_as(NSString *text, NSString *home, NSString *user, NSString *fullName, NSString *host)
{
    NSMutableString *s = [text mutableCopy] ?: [NSMutableString string];
    for (NSArray<NSString *> *p in crashlog_places) if (p[0].length > 1) [s replaceOccurrencesOfString:p[0] withString:p[1] options:NSCaseInsensitiveSearch range:NSMakeRange(0, s.length)];
    if (home.length > 1) [s replaceOccurrencesOfString:home withString:@"~" options:0 range:NSMakeRange(0, s.length)];
    crashlog_sub(s, @"[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\\.[A-Za-z]{2,}", @"(e-mail)", 0);                /* (before the names an address holds) */
    if (user.length > 1) {
        [s replaceOccurrencesOfString:[@"/Users/" stringByAppendingString:user] withString:@"~" options:NSCaseInsensitiveSearch range:NSMakeRange(0, s.length)];
        crashlog_sub(s, crashlog_word(user), @"user", NSRegularExpressionCaseInsensitive);
    }
    if (host.length > 1) {                                       /* the computer's name, also as Windows gives it (15 characters, upper case) */
        NSString *bare = [host hasSuffix:@".local"] ? [host substringToIndex:host.length - 6] : host;
        crashlog_sub(s, crashlog_word(host), @"this-mac", NSRegularExpressionCaseInsensitive);
        if (bare.length > 2) crashlog_sub(s, crashlog_word(bare), @"this-mac", NSRegularExpressionCaseInsensitive);
        if (bare.length > 15) crashlog_sub(s, crashlog_word([bare substringToIndex:15]), @"this-mac", NSRegularExpressionCaseInsensitive);
    }
    if (fullName.length > 2) {
        crashlog_sub(s, crashlog_word(fullName), @"user", NSRegularExpressionCaseInsensitive);
        for (NSString *part in [fullName componentsSeparatedByCharactersInSet:NSCharacterSet.whitespaceCharacterSet])   /* first or last name alone, as written */
            if (part.length > 2) crashlog_sub(s, crashlog_word(part), @"user", 0);
    }
    crashlog_sub(s, @"/Users/[^/\\s]+", @"/Users/someone", 0);                                     /* another account's home */
    crashlog_sub(s, @"/Volumes/[^/\\n]+", @"/Volumes/drive", 0);                                     /* drive names */
    crashlog_sub(s, @"[^/\\\\\\n\"'(),:<>|]+\\.(dssave|dsasave|dsparty)(?![A-Za-z0-9])", @"(saved game).$1", NSRegularExpressionCaseInsensitive);   /* saves carry the hero's or player's name */
    crashlog_sub(s, @"(~|/Users/someone|/Volumes/drive)(?:/[^/~\\n:\"'<>|()]+)+/([^/~\\s:\"'<>|()]+)", @"$1/…/$2", 0);   /* the player's folders */
    crashlog_sub(s, @"(?<![0-9.])(?!(?:127\\.0\\.0\\.1|0\\.0\\.0\\.0)(?![0-9.]))(?:[0-9]{1,3}\\.){3}[0-9]{1,3}(?![0-9.])", @"(address)", 0);
    crashlog_sub(s, @"(?<![0-9A-Fa-f\\:])(?:[0-9A-Fa-f]{2}[\\-\\:]){5}[0-9A-Fa-f]{2}(?![0-9A-Fa-f\\:])", @"(hardware address)", 0);
    crashlog_sub(s, @"(?<![0-9A-Za-z_:])(?:(?:[0-9A-Fa-f]{1,4}:){7}[0-9A-Fa-f]{1,4}|(?:[0-9A-Fa-f]{1,4}(?::[0-9A-Fa-f]{1,4})*)?::[0-9A-Fa-f]{1,4}(?::[0-9A-Fa-f]{1,4})*)(?![0-9A-Za-z_:])", @"(address)", 0);   /* IPv6 */
    crashlog_sub(s, @"(?<![<0-9A-Fa-f])[0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{12}", @"(id)", 0);   /* (a binary image's <uuid> names a build: kept) */
    return s;
}
static void crashlog_places_set(NSString *data)
{
    NSMutableArray *a = [NSMutableArray array]; NSBundle *b = NSBundle.mainBundle;
    if ([b.bundlePath hasSuffix:@".app"]) [a addObject:@[b.bundlePath, @"(app)"]];
    NSDictionary *cfg = [NSDictionary dictionaryWithContentsOfFile:[b.resourcePath stringByAppendingPathComponent:@"launch.plist"]];
    for (NSString *g in @[@(getenv("DS_GAME_DIR") ?: ""), [cfg[@"game"] isKindOfClass:NSString.class] ? cfg[@"game"] : @""]) if (g.length > 1) [a addObject:@[g, @"(game folder)"]];
    if (data.length > 1) [a addObject:@[data, @"(data folder)"]];
    [a sortUsingComparator:^NSComparisonResult(NSArray *x, NSArray *y) { return [@([y[0] length]) compare:@([x[0] length])]; }];   /* the longest first: one can hold another */
    crashlog_places = a;
}
static NSString *crashlog_scrub(NSString *text)
{
    char hn[256] = ""; gethostname(hn, sizeof hn - 1);
    return crashlog_scrub_as(text, NSHomeDirectory(), NSUserName(), NSFullUserName(), @(hn));
}

/* A section of the runtime's report: the lines after its heading, up to the next heading (a line in capitals). */
static BOOL crashlog_heading_line(NSString *l)   /* "THREADS (...)", "LOG (end of ...)": a first word in capitals, at the margin */
{
    NSString *w = [l componentsSeparatedByString:@" "].firstObject;
    return w.length >= 3 && [w isEqualToString:w.uppercaseString] && [w rangeOfCharacterFromSet:NSCharacterSet.lowercaseLetterCharacterSet].location == NSNotFound &&
           [[NSCharacterSet uppercaseLetterCharacterSet] characterIsMember:[w characterAtIndex:0]];
}
static NSArray<NSString *> *crashlog_section(NSArray<NSString *> *lines, NSString *heading)
{
    NSMutableArray *out = nil; BOOL toEnd = [heading isEqualToString:@"LOG"];   /* the log is the last section: all of it */
    for (NSString *l in lines) {
        if (out && !toEnd && crashlog_heading_line(l)) break;
        if (out) [out addObject:l];
        else if ([l hasPrefix:heading] && crashlog_heading_line(l)) out = [NSMutableArray array];
    }
    return out ?: @[];
}
/* The launcher's choices that matter for a crash, from <data>/launcher.plist. */
static NSString *crashlog_options(NSString *data)
{
    NSDictionary *saved = [NSDictionary dictionaryWithContentsOfFile:[data stringByAppendingPathComponent:@"launcher.plist"]] ?: @{};
    NSMutableArray *p = [NSMutableArray array];
    for (NSString *k in CRASHLOG_OPTIONS) { id v = saved[k]; if ([v isKindOfClass:NSString.class] || [v isKindOfClass:NSNumber.class]) [p addObject:[NSString stringWithFormat:@"%@ %@", k, v]]; }
    const char *keys[] = {"DS_DISPLAY", "DS_WINDOW_MODE", "DS_NOTCH", "DSR_VSYNC", "DSR_FPSCAP", "DS_FPS", "DS_RENDERER"};    /* what the launcher passed on */
    for (unsigned k = 0; k < sizeof keys / sizeof *keys; k++) { const char *v = getenv(keys[k]); if (v && strlen(v) < 24) [p addObject:[NSString stringWithFormat:@"%s=%s", keys[k], v]]; }
    return p.count ? [p componentsJoinedByString:@", "] : @"(defaults)";
}

/* The report's head: the game, its build, the Mac and the options, then how it ended. */
static NSMutableArray<NSString *> *crashlog_head(NSString *build, NSString *options, NSString *ended)
{
    return [NSMutableArray arrayWithObjects:[CRASHLOG_GAME stringByAppendingString:@": crash report"], @"",
        [@"Game: " stringByAppendingString:CRASHLOG_GAME], [@"Build: " stringByAppendingString:build ?: @"unknown"],
        [NSString stringWithFormat:@"macOS: %@ (%@)", crashlog_sysctl("kern.osproductversion"), crashlog_sysctl("kern.osversion")],
        [NSString stringWithFormat:@"Mac: %@ (%@)", crashlog_sysctl("hw.model"), crashlog_sysctl("machdep.cpu.brand_string")],
        [@"Options: " stringByAppendingString:options ?: @"(defaults)"], @"", [@"Ended: " stringByAppendingString:ended], nil];
}
/* The report's end: the last lines of the session log (blank lines left out), the note, everything scrubbed. */
static NSString *crashlog_finish(NSMutableArray<NSString *> *out, NSArray<NSString *> *log)
{
    NSMutableArray *tail = [NSMutableArray array]; for (NSString *l in log) if ([l stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet].length) [tail addObject:l];
    if (tail.count) { [out addObject:@""]; [out addObject:@"Session log (last lines):"];
                      [out addObjectsFromArray:[tail subarrayWithRange:NSMakeRange(tail.count > CRASHLOG_LOG_LINES ? tail.count - CRASHLOG_LOG_LINES : 0, MIN(tail.count, (NSUInteger)CRASHLOG_LOG_LINES))]]; }
    [out addObjectsFromArray:@[@"", CRASHLOG_NOTE]];
    return crashlog_scrub([out componentsJoinedByString:@"\n"]);
}
/* The runtime's "settings:" line without the settings that name the player, a folder, a file or an address. */
static NSString *crashlog_settings(NSString *line)
{
    NSUInteger at = NSMaxRange([line rangeOfString:@" settings:"]); NSString *all = [line substringFromIndex:at];
    NSMutableString *t = [all mutableCopy]; crashlog_sub(t, @" (?=(?:DS|DSR|W32)_[A-Z0-9_]+=)", @"\n", 0);
    NSMutableArray *keep = [NSMutableArray array];
    for (NSString *kv in [t componentsSeparatedByString:@"\n"]) {
        NSString *k = [kv componentsSeparatedByString:@"="].firstObject;
        if (!kv.length || [@[@"DS_COMPUTERNAME", @"DS_USERNAME", @"DS_STEAM_IDENTITY", @"DS_ARGS", @"DS_SCRIPT", @"DS_CMDFILE"] containsObject:k]) continue;
        if ([kv rangeOfCharacterFromSet:[NSCharacterSet characterSetWithCharactersInString:@"/\\@~"]].location != NSNotFound) continue;
        [keep addObject:[kv stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet]];
    }
    return [NSString stringWithFormat:@"%@ %@", [line substringToIndex:at], keep.count ? [keep componentsJoinedByString:@" "] : @"(defaults)"];
}
/* The code that failed, for the title and for telling whether two reports are the same crash: "f_00405100 write". */
static NSString *crashlog_signature(NSString *text)
{
    NSRegularExpression *re = [NSRegularExpression regularExpressionWithPattern:@"^  failed in: ([A-Za-z_][A-Za-z0-9_]{0,80})\\+0x[0-9a-f]+[^\\n]*?(?:, (read|write) of x86 address [0-9a-f]{8})?$" options:NSRegularExpressionAnchorsMatchLines error:nil];
    NSTextCheckingResult *m = [re firstMatchInString:text ?: @"" options:0 range:NSMakeRange(0, text.length)];
    if (!m) return @"";
    NSString *fn = [text substringWithRange:[m rangeAtIndex:1]]; NSRange k = [m rangeAtIndex:2];
    return k.location == NSNotFound ? fn : [NSString stringWithFormat:@"%@ %@", fn, [text substringWithRange:k]];
}

/* Saved in <data>/crash-logs, the newest CRASHLOG_KEPT kept. */
static NSString *crashlog_save(NSString *text, NSString *data, NSString *kind)
{
    NSString *dir = [data stringByAppendingPathComponent:@"crash-logs"]; NSFileManager *fm = NSFileManager.defaultManager;
    if (![fm createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil]) return nil;
    NSDateFormatter *f = [NSDateFormatter new]; f.locale = [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"]; f.dateFormat = @"yyyy-MM-dd_HH-mm-ss";
    NSString *path = [dir stringByAppendingPathComponent:[NSString stringWithFormat:@"%@-%@.txt", kind, [f stringFromDate:[NSDate date]]]];
    if (![text writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:nil]) return nil;
    NSMutableArray *all = [NSMutableArray array];
    for (NSString *n in [fm contentsOfDirectoryAtPath:dir error:nil]) if ([n.pathExtension isEqualToString:@"txt"]) [all addObject:n];
    [all sortUsingComparator:^NSComparisonResult(NSString *a, NSString *b) {                      /* newest first, by the stamp */
        NSString *sa = a.length >= 23 ? [a substringFromIndex:a.length - 23] : a, *sb = b.length >= 23 ? [b substringFromIndex:b.length - 23] : b;
        return [sb compare:sa]; }];
    for (NSUInteger k = CRASHLOG_KEPT; k < all.count; k++) [fm removeItemAtPath:[dir stringByAppendingPathComponent:all[k]] error:nil];
    return path;
}

/* The GitHub page that files the report: a new issue with the title and text filled in, for the player to submit. */
static NSString *crashlog_escape(NSString *s)
{
    NSMutableCharacterSet *ok = [NSMutableCharacterSet alphanumericCharacterSet]; [ok addCharactersInString:@"-._~"];   /* '+', '&', '=' escaped too */
    return [s stringByAddingPercentEncodingWithAllowedCharacters:ok] ?: @"";
}
static NSURL *crashlog_issue_url(NSString *title, NSString *text)
{
    NSString *base = [NSString stringWithFormat:@"https://github.com/%@/issues/new?labels=crash&title=%@&body=", CRASHLOG_REPO, crashlog_escape(title)];
    NSString *tail = @"\n```\n\nThe full report is on your clipboard: paste it here, or drag in the file you saved.\n\nWhat were you doing when it stopped? (optional)\n";
    NSString *body = [NSString stringWithFormat:@"```\n%@%@", text, tail];
    for (NSUInteger keep = text.length; base.length + crashlog_escape(body).length > CRASHLOG_URL_MAX && keep > 200; ) {   /* a URL GitHub accepts */
        keep = keep * 4 / 5;
        body = [NSString stringWithFormat:@"```\n%@\n… (cut: the full report has the rest)%@", [text substringToIndex:keep], tail];
    }
    return [NSURL URLWithString:[base stringByAppendingString:crashlog_escape(body)]];
}
static NSString *crashlog_title(NSString *ended, NSString *text)
{
    NSString *why = ended, *sig = crashlog_signature(text);
    for (NSString *l in [text componentsSeparatedByString:@"\n"]) if ([l hasPrefix:@"  "] && l.length > 4) { why = [l stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet]; break; }
    if (sig.length) why = [@"crash in " stringByAppendingString:sig];
    if (why.length > 90) why = [[why substringToIndex:90] stringByAppendingString:@"…"];
    return crashlog_scrub([NSString stringWithFormat:@"%@: %@", sig.length ? CRASHLOG_GAME : [@"Crash: " stringByAppendingString:CRASHLOG_GAME], why]);
}

/* ---- the report macOS writes for Apple (the .ips file), in Apple's own text layout ---- */
static NSDictionary *crashlog_ips_read(NSString *path, NSDictionary **header)
{
    NSString *text = [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:nil];
    NSRange nl = text ? [text rangeOfString:@"\n"] : NSMakeRange(NSNotFound, 0);
    if (nl.location == NSNotFound) return nil;
    if (header) { id h = [NSJSONSerialization JSONObjectWithData:[[text substringToIndex:nl.location] dataUsingEncoding:NSUTF8StringEncoding] options:0 error:nil];
                  *header = [h isKindOfClass:NSDictionary.class] ? h : @{}; }
    id body = [NSJSONSerialization JSONObjectWithData:[[text substringFromIndex:nl.location] dataUsingEncoding:NSUTF8StringEncoding] options:0 error:nil];
    return [body isKindOfClass:NSDictionary.class] ? body : nil;
}
/* The newest .ips macOS wrote for the program `name` (and the process `pid`, when not 0) since `since`. */
static NSString *crashlog_ips_path(NSString *name, pid_t pid, NSDate *since)
{
    NSString *dir = [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Logs/DiagnosticReports"], *best = nil; NSDate *bestDate = nil;
    for (NSString *f in [NSFileManager.defaultManager contentsOfDirectoryAtPath:dir error:nil]) {
        if (![f.pathExtension isEqualToString:@"ips"] || ![f hasPrefix:[name stringByAppendingString:@"-"]]) continue;
        NSString *path = [dir stringByAppendingPathComponent:f];
        NSDate *d = [NSFileManager.defaultManager attributesOfItemAtPath:path error:nil].fileModificationDate;
        if (!d || [d timeIntervalSinceDate:since] < -5 || (bestDate && [d compare:bestDate] != NSOrderedDescending)) continue;
        if (pid && [crashlog_ips_read(path, NULL)[@"pid"] intValue] != pid) continue;
        best = path; bestDate = d;
    }
    return best;
}
static NSString *crashlog_num(id n) { return [n isKindOfClass:NSNumber.class] ? [NSString stringWithFormat:@"0x%016llx", [n unsignedLongLongValue]] : @"?"; }
static NSString *crashlog_str(id s) { return [s isKindOfClass:NSString.class] ? s : [s isKindOfClass:NSNumber.class] ? [s stringValue] : @""; }
/* The .ips as Apple shows it: the process, the exception, every thread's backtrace, the crashed thread's registers and
 * the binary images. Returns @[the whole text, its start (up to the crashed thread's backtrace)]. Identifiers of the
 * machine in the file (the crash reporter key, boot and sleep ids) are left out. */
static NSArray<NSString *> *crashlog_apple_text(NSString *path, NSString *version)
{
    NSDictionary *h = nil, *b = crashlog_ips_read(path, &h);
    if (!b) return nil;
    NSMutableArray *L = [NSMutableArray array];
    void (^kv)(NSString *, NSString *) = ^(NSString *k, NSString *v) { if (v.length) [L addObject:[NSString stringWithFormat:@"%-23s%@", [k stringByAppendingString:@":"].UTF8String, v]]; };
    NSDictionary *bi = [b[@"bundleInfo"] isKindOfClass:NSDictionary.class] ? b[@"bundleInfo"] : @{};
    NSDictionary *os = [b[@"osVersion"] isKindOfClass:NSDictionary.class] ? b[@"osVersion"] : @{};
    kv(@"Process", [NSString stringWithFormat:@"%@ [%@]", crashlog_str(b[@"procName"]), crashlog_str(b[@"pid"])]);
    kv(@"Path", crashlog_str(b[@"procPath"]));
    kv(@"Identifier", crashlog_str(bi[@"CFBundleIdentifier"]).length ? crashlog_str(bi[@"CFBundleIdentifier"]) : crashlog_str(b[@"procName"]));
    kv(@"Version", version.length ? version : crashlog_str(bi[@"CFBundleShortVersionString"]));
    kv(@"Code Type", [NSString stringWithFormat:@"%@ (%@)", crashlog_str(b[@"cpuType"]), [b[@"translated"] boolValue] ? @"Translated" : @"Native"]);
    kv(@"Parent Process", [NSString stringWithFormat:@"%@ [%@]", crashlog_str(b[@"parentProc"]), crashlog_str(b[@"parentPid"])]);
    NSString *(^noZone)(NSString *) = ^(NSString *t) { NSMutableString *m = [t mutableCopy]; crashlog_sub(m, @" [+-][0-9]{4}$", @"", 0); return m; };   /* (the time zone says where the player is) */
    kv(@"Date/Time", noZone(crashlog_str(b[@"captureTime"])));
    kv(@"Launch Time", noZone(crashlog_str(b[@"procLaunch"])));
    kv(@"OS Version", [NSString stringWithFormat:@"%@ (%@)", crashlog_str(os[@"train"]), crashlog_str(os[@"build"])]);
    kv(@"Hardware Model", crashlog_str(b[@"modelCode"]));
    [L addObject:@""];
    NSDictionary *ex = [b[@"exception"] isKindOfClass:NSDictionary.class] ? b[@"exception"] : @{};
    kv(@"Exception Type", [NSString stringWithFormat:@"%@ (%@)", crashlog_str(ex[@"type"]), crashlog_str(ex[@"signal"])]);
    kv(@"Exception Codes", crashlog_str(ex[@"codes"]));
    kv(@"Exception Subtype", crashlog_str(ex[@"subtype"]));
    NSDictionary *te = [b[@"termination"] isKindOfClass:NSDictionary.class] ? b[@"termination"] : @{};
    if (te.count) kv(@"Termination Reason", [NSString stringWithFormat:@"Namespace %@, Code %@ %@", crashlog_str(te[@"namespace"]), crashlog_str(te[@"code"]), crashlog_str(te[@"indicator"])]);
    if ([b[@"asi"] isKindOfClass:NSDictionary.class])
        for (NSString *k in b[@"asi"]) for (id m in ([b[@"asi"][k] isKindOfClass:NSArray.class] ? b[@"asi"][k] : @[])) [L addObject:[NSString stringWithFormat:@"Application Specific Information: %@", crashlog_str(m)]];
    NSArray *images = [b[@"usedImages"] isKindOfClass:NSArray.class] ? b[@"usedImages"] : @[];
    NSArray *threads = [b[@"threads"] isKindOfClass:NSArray.class] ? b[@"threads"] : @[];
    NSInteger fault = [b[@"faultingThread"] isKindOfClass:NSNumber.class] ? [b[@"faultingThread"] integerValue] : -1;
    if (fault < 0) for (NSInteger k = 0; k < (NSInteger)threads.count; k++) if ([threads[k][@"triggered"] boolValue]) { fault = k; break; }
    [L addObject:@""]; kv(@"Triggered by Thread", [NSString stringWithFormat:@"%ld", (long)fault]); [L addObject:@""];
    NSUInteger shortEnd = L.count;
    for (NSInteger t = 0; t < (NSInteger)threads.count; t++) {
        NSDictionary *th = [threads[t] isKindOfClass:NSDictionary.class] ? threads[t] : @{};
        NSString *extra = crashlog_str(th[@"queue"]).length ? [@"  Dispatch queue: " stringByAppendingString:crashlog_str(th[@"queue"])] : crashlog_str(th[@"name"]).length ? [@" " stringByAppendingString:crashlog_str(th[@"name"])] : @"";
        [L addObject:[NSString stringWithFormat:@"Thread %ld%@::%@", (long)t, t == fault ? @" Crashed" : @"", extra]];
        NSArray *frames = [th[@"frames"] isKindOfClass:NSArray.class] ? th[@"frames"] : @[];
        for (NSUInteger i = 0; i < frames.count; i++) {
            NSDictionary *fr = frames[i]; NSInteger ii = [fr[@"imageIndex"] isKindOfClass:NSNumber.class] ? [fr[@"imageIndex"] integerValue] : -1;
            NSDictionary *im = ii >= 0 && ii < (NSInteger)images.count && [images[ii] isKindOfClass:NSDictionary.class] ? images[ii] : @{};
            unsigned long long addr = [im[@"base"] unsignedLongLongValue] + [fr[@"imageOffset"] unsignedLongLongValue];
            NSString *sym = crashlog_str(fr[@"symbol"]);
            if (sym.length > 96) sym = [[sym substringToIndex:96] stringByAppendingString:@"…"];   /* (C++ names can run to thousands) */
            NSString *where = sym.length ? [NSString stringWithFormat:@"%@ + %lld", sym, [fr[@"symbolLocation"] longLongValue]]
                                         : [NSString stringWithFormat:@"0x%llx + %llu", [im[@"base"] unsignedLongLongValue], [fr[@"imageOffset"] unsignedLongLongValue]];
            [L addObject:[NSString stringWithFormat:@"%-4lu%-30s\t0x%016llx %@", (unsigned long)i, (crashlog_str(im[@"name"]).length ? crashlog_str(im[@"name"]) : @"???").UTF8String, addr, where]];
        }
        [L addObject:@""];
        if (t == fault) shortEnd = L.count;
    }
    NSDictionary *ts = fault >= 0 && fault < (NSInteger)threads.count && [threads[fault][@"threadState"] isKindOfClass:NSDictionary.class] ? threads[fault][@"threadState"] : nil;
    if (ts) {
        [L addObject:[NSString stringWithFormat:@"Thread %ld crashed with ARM Thread State (64-bit):", (long)fault]];
        NSArray *x = [ts[@"x"] isKindOfClass:NSArray.class] ? ts[@"x"] : @[]; NSMutableString *row = [NSMutableString string];
        for (NSUInteger i = 0; i < x.count; i++) {
            [row appendFormat:@"%6s: %@", [NSString stringWithFormat:@"x%lu", (unsigned long)i].UTF8String, crashlog_num(x[i][@"value"])];
            if (i % 4 == 3 || i + 1 == x.count) { [L addObject:[@"  " stringByAppendingString:row]]; [row setString:@""]; }
        }
        NSMutableString *r2 = [NSMutableString string];
        for (NSString *k in @[@"fp", @"lr", @"sp", @"pc", @"cpsr"]) if ([ts[k] isKindOfClass:NSDictionary.class]) [r2 appendFormat:@"%6s: %@", k.UTF8String, crashlog_num(ts[k][@"value"])];
        if (r2.length) [L addObject:[@"  " stringByAppendingString:r2]];
        NSMutableString *r3 = [NSMutableString string];
        if ([ts[@"far"] isKindOfClass:NSDictionary.class]) [r3 appendFormat:@"   far: %@", crashlog_num(ts[@"far"][@"value"])];
        if ([ts[@"esr"] isKindOfClass:NSDictionary.class]) [r3 appendFormat:@"  esr: %@ %@", crashlog_num(ts[@"esr"][@"value"]), crashlog_str(ts[@"esr"][@"description"])];
        if (r3.length) [L addObject:[@"  " stringByAppendingString:r3]];
        [L addObject:@""];
    }
    [L addObject:@"Binary Images:"];
    for (NSDictionary *im in images) {
        if (![im isKindOfClass:NSDictionary.class]) continue;
        unsigned long long base = [im[@"base"] unsignedLongLongValue], size = [im[@"size"] unsignedLongLongValue];
        NSString *ver = crashlog_str(im[@"CFBundleShortVersionString"]).length ? crashlog_str(im[@"CFBundleShortVersionString"]) : @"*";
        [L addObject:[NSString stringWithFormat:@"%18s - %18s %@ (%@) <%@> %@", [NSString stringWithFormat:@"0x%llx", base].UTF8String,
                      [NSString stringWithFormat:@"0x%llx", base + (size ? size - 1 : 0)].UTF8String, crashlog_str(im[@"name"]).length ? crashlog_str(im[@"name"]) : @"???",
                      ver, crashlog_str(im[@"uuid"]), crashlog_str(im[@"path"])]];
    }
    return @[[L componentsJoinedByString:@"\n"], [[L subarrayWithRange:NSMakeRange(0, MIN(shortEnd, L.count))] componentsJoinedByString:@"\n"]];
}
/* The report: our head (the game, build, options, how it ended), the runtime's own account when there is one, the
 * macOS report in Apple's layout, the end of the session log. Returns @[the whole report, its start for the link]. */
static NSArray<NSString *> *crashlog_report(NSString *build, NSString *options, NSString *heading, NSString *runtimeFull, NSArray<NSString *> *apple, NSArray<NSString *> *log)
{
    NSArray<NSString *> *lines = [runtimeFull ?: @"" componentsSeparatedByString:@"\n"];
    NSMutableArray *head = crashlog_head(build, options, heading);
    for (NSString *l in crashlog_section(lines, @"WHAT HAPPENED")) if (l.length) [head addObject:l];
    NSMutableArray *full = [head mutableCopy]; BOOL on = NO;
    [full addObject:@""];
    for (NSString *l in lines) {                                  /* every section after WHAT HAPPENED, up to the log */
        if (crashlog_heading_line(l)) { if ([l hasPrefix:@"LOG"]) break; on = ![l hasPrefix:@"WHAT"]; }
        if (on) [full addObject:[l containsString:@" settings:"] ? crashlog_settings(l) : l];
    }
    NSArray *failed = crashlog_section(lines, @"FAILED");
    if (failed.count) { [head addObjectsFromArray:@[@"", @"Failed code:"]]; [head addObjectsFromArray:failed]; }
    if (apple) {
        [full addObjectsFromArray:@[@"", @"---- The report macOS wrote for this crash ----", @"", apple[0]]];
        [head addObjectsFromArray:@[@"", @"---- The report macOS wrote for this crash (its start) ----", @"", apple[1]]];
    }
    NSString *whole = crashlog_finish(full, log ?: crashlog_section(lines, @"LOG"));
    return @[whole, crashlog_scrub([head componentsJoinedByString:@"\n"])];
}
/* ---- the window ---- */
static NSURL *crashlog_relay(void)
{
    const char *t = getenv("CRASHLOG_TEST_RELAY"); NSString *a = t ? @(t) : CRASHLOG_RELAY;    /* (tests: a service on this Mac) */
    return a.length ? [NSURL URLWithString:a] : nil;
}
/* What is sent: the report as the window shows it, the player's own words and the title. Nothing else. */
static NSData *crashlog_payload(NSString *title, NSString *text, NSString *note)
{
    NSString *n = crashlog_scrub(note ?: @""); if (n.length > 1000) n = [n substringToIndex:1000];
    return [NSJSONSerialization dataWithJSONObject:@{@"game": CRASHLOG_ID, @"title": title ?: @"", @"signature": crashlog_signature(text), @"note": n, @"report": crashlog_scrub(text)} options:0 error:nil];
}
/* Sends it to the project's service, which files the GitHub issue. `done` runs on the main thread: the issue's page, or why not. */
static void crashlog_post(NSURL *to, NSData *body, void (^done)(NSURL *page, NSString *why))
{
    NSURLSessionConfiguration *cfg = NSURLSessionConfiguration.ephemeralSessionConfiguration;      /* no cookies, no cache */
    cfg.timeoutIntervalForRequest = 30; cfg.waitsForConnectivity = NO;
    NSMutableURLRequest *r = [NSMutableURLRequest requestWithURL:to]; r.HTTPMethod = @"POST"; r.HTTPBody = body;
    [r setValue:@"application/json" forHTTPHeaderField:@"Content-Type"]; [r setValue:@"crash-report/1" forHTTPHeaderField:@"User-Agent"]; [r setValue:@"en" forHTTPHeaderField:@"Accept-Language"];
    [[[NSURLSession sessionWithConfiguration:cfg] dataTaskWithRequest:r completionHandler:^(NSData *d, NSURLResponse *resp, NSError *e) {
        id j = d.length ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil; NSInteger code = [resp isKindOfClass:NSHTTPURLResponse.class] ? ((NSHTTPURLResponse *)resp).statusCode : 0;
        NSString *u = [j isKindOfClass:NSDictionary.class] && [j[@"url"] isKindOfClass:NSString.class] ? j[@"url"] : nil;
        NSURL *page = code == 200 && [u hasPrefix:[NSString stringWithFormat:@"https://github.com/%@/issues/", CRASHLOG_REPO]] ? [NSURL URLWithString:u] : nil;
        NSString *why = page ? nil : code == 429 ? @"too many reports were sent just now" : e ? @"there was no connection to the report service" : @"the report service didn't accept it";
        CFRunLoopPerformBlock(CFRunLoopGetMain(), kCFRunLoopCommonModes, ^{ done(page, why); }); CFRunLoopWakeUp(CFRunLoopGetMain());
    }] resume];
}

@interface CrashLogPanel : NSObject
@property NSString *text, *start, *title, *file; @property NSWindow *window; @property NSTextView *view; @property NSTextField *note, *status; @property NSButton *sendButton; @property NSURL *page; @property BOOL useBrowser;
@end
@implementation CrashLogPanel
- (NSString *)shown { return self.view ? [self.view.string copy] : self.text; }           /* as the player left it: they can take lines out */
- (void)copyText:(id)s { (void)s; [NSPasteboard.generalPasteboard clearContents]; [NSPasteboard.generalPasteboard setString:self.shown forType:NSPasteboardTypeString]; }
- (void)showFile:(id)s { (void)s; if (self.file) [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[[NSURL fileURLWithPath:self.file]]]; }
- (void)close:(id)s { (void)s; [NSApp stopModal]; }
- (BOOL)saveTo:(NSURL *)u
{
    NSString *note = crashlog_scrub(self.note.stringValue ?: @"");
    NSString *t = note.length ? [NSString stringWithFormat:@"%@\n\nWhat I was doing: %@\n", self.shown, note] : [self.shown stringByAppendingString:@"\n"];
    return [t writeToURL:u atomically:YES encoding:NSUTF8StringEncoding error:nil];
}
- (void)saveCopy:(id)s
{
    (void)s; NSSavePanel *p = [NSSavePanel savePanel]; p.nameFieldStringValue = [NSString stringWithFormat:@"%@ %@", CRASHLOG_GAME, self.file.lastPathComponent ?: @"crash.txt"];
    p.message = @"Save the full report as a text file.";
    if ([p runModal] == NSModalResponseOK && p.URL) self.status.stringValue = [self saveTo:p.URL] ? @"The full report was saved." : @"The report couldn't be saved there. Try another folder.";
}
- (void)browser
{
    [self copyText:nil];
    NSString *shown = self.shown, *start = [shown isEqualToString:self.text] && self.start ? self.start : shown;   /* (edited: only what is left) */
    NSURL *u = crashlog_issue_url(self.title, start); if (!u) return;
    const char *test = getenv("CRASHLOG_TEST_SEND");                  /* (tests: the link written to that file, not opened) */
    if (test) [u.absoluteString writeToFile:@(test) atomically:YES encoding:NSUTF8StringEncoding error:nil];
    else [NSWorkspace.sharedWorkspace openURL:u];
}
- (void)send:(id)s
{
    (void)s; NSURL *to = crashlog_relay();
    if (self.page) { [NSWorkspace.sharedWorkspace openURL:self.page]; return; }
    if (!to || self.useBrowser) { [self browser]; return; }
    self.sendButton.enabled = NO; self.sendButton.title = @"Sending…"; self.status.stringValue = @"";
    crashlog_post(to, crashlog_payload(self.title, self.shown, self.note.stringValue), ^(NSURL *page, NSString *why) {
        self.sendButton.enabled = YES; self.page = page; self.useBrowser = !page;
        self.sendButton.title = page ? @"View on GitHub" : @"Open GitHub…";
        self.status.stringValue = page ? @"Sent. Thank you." : [NSString stringWithFormat:@"Not sent: %@. You can use the GitHub page instead, or save the full report.", why];
    });
}
@end

static NSTextField *crashlog_label(NSString *s, NSFont *f, NSColor *c, NSRect r)
{
    NSTextField *t = [NSTextField wrappingLabelWithString:s]; t.font = f; t.textColor = c; t.frame = r; t.selectable = NO; return t;
}
static NSButton *crashlog_button(NSString *title, CrashLogPanel *p, SEL a, NSRect r)
{
    NSButton *b = [NSButton buttonWithTitle:title target:p action:a]; b.frame = r; b.bezelStyle = NSBezelStyleRounded; return b;
}
/* The window a crash brings up: the report as saved, and what to do with it (not shown yet). */
static NSWindow *crashlog_window(CrashLogPanel *p, NSString *heading, NSString *text, NSString *file)
{
    p.text = text; p.file = file; p.title = crashlog_title(heading, text);
    CGFloat W = 760, H = 660; BOOL direct = crashlog_relay() != nil;
    NSWindow *w = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, W, H) styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable backing:NSBackingStoreBuffered defer:NO];
    w.releasedWhenClosed = NO; w.title = [CRASHLOG_GAME stringByAppendingString:@" crash report"]; p.window = w;
    w.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    NSView *v = w.contentView;
    [v addSubview:crashlog_label(heading, [NSFont boldSystemFontOfSize:17], NSColor.labelColor, NSMakeRect(24, H - 46, W - 48, 24))];
    [v addSubview:crashlog_label(@"This is the full report. Your name, folders, saved game names, computer name and network addresses have been taken out. You can delete anything else you want to keep to yourself before you send or save it.",
                                 [NSFont systemFontOfSize:12.5], NSColor.secondaryLabelColor, NSMakeRect(24, H - 86, W - 48, 36))];
    NSScrollView *sv = [[NSScrollView alloc] initWithFrame:NSMakeRect(24, 176, W - 48, H - 274)];
    sv.hasVerticalScroller = YES; sv.borderType = NSBezelBorder;
    NSTextView *tv = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, sv.contentSize.width, sv.contentSize.height)];
    tv.editable = YES; tv.selectable = YES; tv.richText = NO; tv.allowsUndo = YES; tv.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
    tv.automaticQuoteSubstitutionEnabled = NO; tv.automaticDashSubstitutionEnabled = NO; tv.automaticTextReplacementEnabled = NO; tv.automaticSpellingCorrectionEnabled = NO; tv.continuousSpellCheckingEnabled = NO;
    tv.textContainerInset = NSMakeSize(6, 6); tv.string = text; tv.autoresizingMask = NSViewWidthSizable; sv.documentView = tv; p.view = tv;
    [v addSubview:sv];
    NSTextField *note = [[NSTextField alloc] initWithFrame:NSMakeRect(24, 140, W - 48, 24)]; note.placeholderString = @"What were you doing when it stopped? (optional)"; p.note = note;
    [v addSubview:note];
    [v addSubview:crashlog_label(direct ? @"Send report posts this report, and what you wrote above, on the project's public GitHub page, where anyone can read it. No account is needed. Nothing is sent unless you press it."
                                        : @"Send report copies the report and opens the project's public GitHub page with its start filled in: paste the rest there and submit it (this needs a GitHub account). Nothing is sent before that.",
                                 [NSFont systemFontOfSize:11], NSColor.secondaryLabelColor, NSMakeRect(24, 100, W - 48, 32))];
    p.status = crashlog_label(@"", [NSFont systemFontOfSize:12 weight:NSFontWeightMedium], NSColor.labelColor, NSMakeRect(24, 58, W - 48, 34)); [v addSubview:p.status];
    [v addSubview:crashlog_button(@"Save full report…", p, @selector(saveCopy:), NSMakeRect(20, 16, 150, 32))];
    [v addSubview:crashlog_button(@"Copy", p, @selector(copyText:), NSMakeRect(172, 16, 80, 32))];
    if (file) [v addSubview:crashlog_button(@"Show the file", p, @selector(showFile:), NSMakeRect(254, 16, 120, 32))];
    NSButton *close = crashlog_button(@"Close", p, @selector(close:), NSMakeRect(W - 268, 16, 100, 32)); close.keyEquivalent = @"\033";
    NSButton *send = crashlog_button(@"Send report", p, @selector(send:), NSMakeRect(W - 166, 16, 146, 32)); send.keyEquivalent = @"\r"; p.sendButton = send;
    [v addSubview:close]; [v addSubview:send];
    return w;
}
static void crashlog_present_report(NSString *heading, NSString *text, NSString *start, NSString *file)
{
    __attribute__((objc_precise_lifetime)) CrashLogPanel *p = [CrashLogPanel new];   /* (the buttons' target, held while the window is up) */
    NSWindow *w = crashlog_window(p, heading, text, file); p.start = start;
    id obs = [[NSNotificationCenter defaultCenter] addObserverForName:NSWindowWillCloseNotification object:w queue:nil usingBlock:^(NSNotification *n) { (void)n; [NSApp stopModal]; }];
    if (!NSApp.mainMenu) {                                             /* (the watcher has no menus: Cmd-C, Cmd-V, Cmd-A and Cmd-Z come from one) */
        NSMenu *bar = [NSMenu new], *edit = [[NSMenu alloc] initWithTitle:@"Edit"]; [bar addItem:[NSMenuItem new]]; NSMenuItem *it = [NSMenuItem new]; it.submenu = edit; [bar addItem:it];
        [edit addItemWithTitle:@"Undo" action:@selector(undo:) keyEquivalent:@"z"]; [edit addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"]; [edit addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
        [edit addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"]; [edit addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"]; NSApp.mainMenu = bar;
    }
    [w center]; [NSApp activateIgnoringOtherApps:YES]; [w makeKeyAndOrderFront:nil];
    if (getenv("CRASHLOG_TEST_PRESS")) {   /* (tests: Send pressed after a moment, then the window closed, so a scripted run never hangs on it) */
        double at = atof(getenv("CRASHLOG_TEST_PRESS"));
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(at * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{ [p send:nil]; });
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)((at + (getenv("CRASHLOG_TEST_RELAY") ? 6 : 1)) * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{ [NSApp stopModal]; });
    }
    [NSApp runModalForWindow:w];
    [[NSNotificationCenter defaultCenter] removeObserver:obs]; [w orderOut:nil];
}
static void crashlog_present(NSString *heading, NSString *text, NSString *file) { crashlog_present_report(heading, text, nil, file); }

/* Which runtime reports were shown: CrashReports/.last-shown, a mark on its first line (every report up to it counts as
 * shown; an older file is only that line) and then one name a line. The Native and Nightly apps share the folder, so
 * each looks only at reports its own build wrote (crashlog_ours) and marks only those: one never shows, or hides, the
 * other's crash. */
static NSArray<NSString *> *crashlog_shown_lines(NSString *dir)
{
    NSString *s = [NSString stringWithContentsOfFile:[dir stringByAppendingPathComponent:@".last-shown"] encoding:NSUTF8StringEncoding error:nil];
    NSMutableArray *l = [[(s ?: @"") componentsSeparatedByString:@"\n"] mutableCopy];
    while (l.count > 1 && ![l.lastObject length]) [l removeLastObject];
    if (!l.count) [l addObject:@""];
    return l;
}
static BOOL crashlog_shown(NSString *dir, NSString *f)
{
    NSArray<NSString *> *l = crashlog_shown_lines(dir);
    if (l[0].length && [f compare:l[0]] != NSOrderedDescending) return YES;
    return [[l subarrayWithRange:NSMakeRange(1, l.count - 1)] containsObject:f];
}
static void crashlog_mark_shown(NSString *dir, NSString *f)
{
    if (crashlog_shown(dir, f)) return;
    NSMutableArray<NSString *> *l = [crashlog_shown_lines(dir) mutableCopy];
    [l addObject:f]; while (l.count > 101) [l removeObjectAtIndex:1];    /* (the first line is the mark) */
    [[[l componentsJoinedByString:@"\n"] stringByAppendingString:@"\n"] writeToFile:[dir stringByAppendingPathComponent:@".last-shown"] atomically:YES encoding:NSUTF8StringEncoding error:nil];
}
/* Whether this build wrote a runtime report ("build <id>;" in its SYSTEM part; a report without one counts as ours). */
static BOOL crashlog_ours(NSString *report, NSString *build)
{
    NSFileHandle *h = [NSFileHandle fileHandleForReadingAtPath:report]; NSData *d = [h readDataOfLength:16384]; [h closeFile];
    NSString *s = d ? ([[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding] ?: [[NSString alloc] initWithData:d encoding:NSISOLatin1StringEncoding]) : nil;
    NSRange r = s ? [s rangeOfString:@"  build "] : NSMakeRange(NSNotFound, 0); if (r.location == NSNotFound) return YES;
    NSUInteger e = NSMaxRange(r); NSRange semi = [s rangeOfString:@";" options:0 range:NSMakeRange(e, MIN((NSUInteger)80, s.length - e))];
    return semi.location == NSNotFound || [[s substringWithRange:NSMakeRange(e, semi.location - e)] isEqualToString:build];
}
/* The data folder from a report's path (<data>/CrashReports/<file>). */
static NSString *crashlog_data(NSString *report) { return report.stringByDeletingLastPathComponent.stringByDeletingLastPathComponent; }
static BOOL crashlog_enabled(NSString *data)
{
    return crashlog_pref_on([NSDictionary dictionaryWithContentsOfFile:[data stringByAppendingPathComponent:@"launcher.plist"]] ?: @{});
}
/* The notice's title with this game's name (older notices named Dungeon Siege in every port). */
static NSString *crashlog_heading(NSString *title)
{
    BOOL last = [title hasPrefix:@"Last time"], hang = [title containsString:@"responding"];
    return [NSString stringWithFormat:@"%@%@ %@", last ? @"Last time, " : @"", CRASHLOG_GAME, hang ? @"stopped responding." : @"stopped unexpectedly."];
}
/* Shows a crash: the short log, saved, in its window. Returns the saved file (nil if it could not be written). */
static NSString *crashlog_show(NSString *title, NSString *report)
{
    NSString *data = crashlog_data(report), *heading = crashlog_heading(title); crashlog_places_set(data);
    NSString *full = [NSString stringWithContentsOfFile:report encoding:NSUTF8StringEncoding error:nil];
    if (!full) full = [NSString stringWithContentsOfFile:report encoding:NSISOLatin1StringEncoding error:nil];
    NSDate *when = [NSFileManager.defaultManager attributesOfItemAtPath:report error:nil].fileModificationDate ?: [NSDate date];
    BOOL signal = [full containsString:@"crashed:"] || [full containsString:@"(abort)"];
    NSString *ips = signal && [title hasPrefix:@"Last time"] ? crashlog_ips_path(@(getprogname()), 0, [when dateByAddingTimeInterval:-30]) : nil;   /* (written after the program ended) */
    NSArray *r = crashlog_report(@(DS_BUILD), crashlog_options(data), heading, full, ips ? crashlog_apple_text(ips, @(DS_BUILD)) : nil, nil);
    BOOL hang = [report.lastPathComponent hasPrefix:@"hang-"];
    NSString *file = crashlog_save(r[0], data, hang ? @"hang" : @"crash");
    crashlog_mark_shown(report.stringByDeletingLastPathComponent, report.lastPathComponent);
    crashlog_present_report(heading, r[0], r[1], file);
    return file;
}


/* ---- the watcher: the crash log shown when the program crashes ----
 * The game runs in this process, so a crash takes the window with it. crashlog_watch starts this same program again as a
 * small process of its own (CRASHLOG_WATCH=<pid> in its environment; the constructor below takes it before main) that
 * waits for this one to end. If it crashed (the runtime's report of this run, or the report macOS wrote for this pid),
 * the watcher shows the crash log at once; if it ended normally, the watcher quits unseen. */
static BOOL crashlog_watching;
/* A normal end (exit(): Quit, the game's own exit) leaves CrashReports/.exited-<pid> for the watcher, which then knows
 * there is no report from macOS to wait for; a crash on a signal never runs exit's handlers. */
static char crashlog_exit_mark[1200];
static void crashlog_exited(void) { if (*crashlog_exit_mark) { int fd = open(crashlog_exit_mark, O_WRONLY | O_CREAT, 0644); if (fd >= 0) close(fd); } }
static void crashlog_setenv(NSMutableArray *env, NSString *k, NSString *v) { if (v.length) [env addObject:[NSString stringWithFormat:@"%@=%@", k, v]]; }
static BOOL crashlog_watch(NSString *data, NSString *log, NSString *build, NSString *options)
{
    if (crashlog_watching || getenv("CRASHLOG_NO_WATCH")) return crashlog_watching;
    char exe[PATH_MAX]; uint32_t n = sizeof exe; if (_NSGetExecutablePath(exe, &n)) return NO;
    extern char **environ; NSMutableArray *env = [NSMutableArray array];
    for (char **e = environ; *e; e++) if (strncmp(*e, "CRASHLOG_WATCH", 14)) [env addObject:@(*e)];
    crashlog_setenv(env, @"CRASHLOG_WATCH", [NSString stringWithFormat:@"%d", getpid()]);
    crashlog_setenv(env, @"CRASHLOG_WATCH_START", [NSString stringWithFormat:@"%.0f", NSDate.date.timeIntervalSince1970]);
    crashlog_setenv(env, @"CRASHLOG_WATCH_NAME", @(getprogname()));
    crashlog_setenv(env, @"CRASHLOG_WATCH_DATA", data); crashlog_setenv(env, @"CRASHLOG_WATCH_LOG", log);
    crashlog_setenv(env, @"CRASHLOG_WATCH_BUILD", build); crashlog_setenv(env, @"CRASHLOG_WATCH_OPTIONS", options);
    char **envp = calloc(env.count + 1, sizeof *envp); for (NSUInteger k = 0; k < env.count; k++) envp[k] = strdup([env[k] UTF8String]);
    posix_spawnattr_t at; posix_spawnattr_init(&at);
    short flags = POSIX_SPAWN_CLOEXEC_DEFAULT;                        /* (none of this process's files: a lock it holds dies with it) */
#ifdef POSIX_SPAWN_SETSID
    flags |= POSIX_SPAWN_SETSID;
#endif
    posix_spawnattr_setflags(&at, flags);
    posix_spawn_file_actions_t fa; posix_spawn_file_actions_init(&fa);
    for (int fd = 0; fd < 3; fd++) posix_spawn_file_actions_addopen(&fa, fd, "/dev/null", fd ? O_WRONLY : O_RDONLY, 0);
    char *argv[] = {exe, NULL}; pid_t w = 0;
    crashlog_watching = posix_spawn(&w, exe, &fa, &at, argv, envp) == 0;
    if (crashlog_watching) {
        NSString *dir = [data stringByAppendingPathComponent:@"CrashReports"];
        [NSFileManager.defaultManager createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
        snprintf(crashlog_exit_mark, sizeof crashlog_exit_mark, "%s/.exited-%d", dir.fileSystemRepresentation, (int)getpid());
        atexit(crashlog_exited);
    }
    posix_spawn_file_actions_destroy(&fa); posix_spawnattr_destroy(&at);
    for (NSUInteger k = 0; k < env.count; k++) free(envp[k]); free(envp);
    return crashlog_watching;
}
/* In the watcher: the process ended; its crash, if it crashed. */
static void crashlog_watch_report(pid_t pid, NSString *name, NSDate *since, NSString *data, NSString *log, NSString *build, NSString *options)
{
    NSString *dir = [data stringByAppendingPathComponent:@"CrashReports"], *runtime = nil, *bld = build.length ? build : @(DS_BUILD);
    crashlog_places_set(data);
    NSString *exited = [dir stringByAppendingPathComponent:[NSString stringWithFormat:@".exited-%d", (int)pid]];
    BOOL normal_end = [NSFileManager.defaultManager fileExistsAtPath:exited];
    [NSFileManager.defaultManager removeItemAtPath:exited error:nil];
    for (NSString *f in [NSFileManager.defaultManager contentsOfDirectoryAtPath:dir error:nil]) {   /* the runtime's report of this run */
        if (!([f hasPrefix:@"crash-"] || ([f hasPrefix:@"hang-"] && ![f hasPrefix:@"hang-recovered-"])) || crashlog_shown(dir, f)) continue;
        if (!crashlog_ours([dir stringByAppendingPathComponent:f], bld)) continue;
        NSDate *d = [NSFileManager.defaultManager attributesOfItemAtPath:[dir stringByAppendingPathComponent:f] error:nil].fileModificationDate;
        if (d && [d timeIntervalSinceDate:since] >= -1 && (!runtime || [f compare:runtime.lastPathComponent] == NSOrderedDescending)) runtime = [dir stringByAppendingPathComponent:f];
    }
    NSString *full = runtime ? ([NSString stringWithContentsOfFile:runtime encoding:NSUTF8StringEncoding error:nil] ?: [NSString stringWithContentsOfFile:runtime encoding:NSISOLatin1StringEncoding error:nil]) : nil;
    BOOL signal = !runtime || [full containsString:@"crashed:"] || [full containsString:@"(abort)"];
    if (!runtime && normal_end) return;                              /* ended normally: no report from macOS to wait for */
    NSString *ips = nil;                                              /* macOS writes its report a moment after the end */
    for (int k = 0, tries = signal ? 40 : 6; k < tries && !(ips = crashlog_ips_path(name, pid, since)); k++) usleep(500000);
    if (!ips && !runtime) return;                                     /* ended normally */
    BOOL hang = [runtime.lastPathComponent hasPrefix:@"hang-"];
    NSString *heading = [NSString stringWithFormat:@"%@ %@", CRASHLOG_GAME, hang && !ips ? @"stopped responding." : @"stopped unexpectedly."];
    NSArray<NSString *> *logLines = log.length ? [([NSString stringWithContentsOfFile:log encoding:NSUTF8StringEncoding error:nil] ?: @"") componentsSeparatedByString:@"\n"] : nil;
    NSArray *r = crashlog_report(build.length ? build : @(DS_BUILD), options, heading, full, ips ? crashlog_apple_text(ips, build) : nil, logLines);
    NSString *file = crashlog_save(r[0], data, hang && !ips ? @"hang" : @"crash");
    if (runtime) crashlog_mark_shown(dir, runtime.lastPathComponent);
    [NSFileManager.defaultManager removeItemAtPath:[data stringByAppendingPathComponent:@"crash-logs/.session"] error:nil];
    if (getenv("CRASHLOG_WATCH_NO_WINDOW")) { printf("%s\n", file.UTF8String); return; }   /* (tests: the report only) */
    [NSApplication sharedApplication]; [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    crashlog_present_report(heading, r[0], r[1], file);
}
__attribute__((constructor)) static void crashlog_watch_main(void)
{
    const char *w = getenv("CRASHLOG_WATCH"); if (!w || !*w) return;
    @autoreleasepool {
        pid_t pid = (pid_t)atoi(w);
        NSString *(^env)(const char *) = ^NSString *(const char *k) { const char *v = getenv(k); return v ? @(v) : nil; };
        NSDate *since = [NSDate dateWithTimeIntervalSince1970:env("CRASHLOG_WATCH_START").doubleValue];
        NSString *name = env("CRASHLOG_WATCH_NAME"), *data = env("CRASHLOG_WATCH_DATA"), *log = env("CRASHLOG_WATCH_LOG"), *build = env("CRASHLOG_WATCH_BUILD"), *options = env("CRASHLOG_WATCH_OPTIONS");
        const char *keys[] = {"CRASHLOG_WATCH", "CRASHLOG_WATCH_START", "CRASHLOG_WATCH_NAME", "CRASHLOG_WATCH_DATA", "CRASHLOG_WATCH_LOG", "CRASHLOG_WATCH_BUILD", "CRASHLOG_WATCH_OPTIONS"};
        for (unsigned k = 0; k < sizeof keys / sizeof *keys; k++) unsetenv(keys[k]);
        int kq = kqueue(); struct kevent ev; EV_SET(&ev, (uintptr_t)pid, EVFILT_PROC, EV_ADD | EV_ONESHOT, NOTE_EXIT, 0, NULL);
        if (kq >= 0 && kevent(kq, &ev, 1, NULL, 0, NULL) == 0) kevent(kq, NULL, 0, &ev, 1, NULL);   /* (already gone: on at once) */
        else while (kill(pid, 0) == 0) usleep(500000);
        if (data.length && name.length) crashlog_watch_report(pid, name, since, data, log, build, options);
    }
    _exit(0);
}

#ifndef CRASHLOG_NO_HOST
static char crashlog_dir[1024];                                          /* the data folder (crashlog_init, beside w32_crash_init) */
static void crashlog_init(const char *data)
{
    snprintf(crashlog_dir, sizeof crashlog_dir, "%s", data ? data : "");
    if (data && crashlog_enabled(@(data)) && !(getenv("DS_TEST") && atoi(getenv("DS_TEST")))) crashlog_watch(@(data), nil, @(DS_BUILD), crashlog_options(@(data)));
}
/* The notice for a report: the crash log when the option is on, the notice from before it otherwise. */
static void show_report_alert(NSString *title, NSString *path)
{
    if (!crashlog_enabled(crashlog_data(path))) show_report_alert_plain(title, path);
    else if (crashlog_watching && ![title hasPrefix:@"Last time"]) return;   /* this run's crash: the watcher shows it once the game has ended */
    else crashlog_show(title, path);
}
/* The game ended with a Windows exception code (0xC0000005...) or a fault without a runtime report of its own this
 * session: one is written now, so the crash log has something to show. The same for an error in the start-up that the
 * game caught itself. Ordinary exit codes are left alone (games quit with codes of their own). Returns the report for game_thread to show, or 0. */
static const char *crashlog_unreported(const char *msg)
{
    if (!crashlog_dir[0] || !crashlog_enabled(@(crashlog_dir))) return 0;
    const char *last = w32_crash_last_path();
    if (last && strstr(last, "/crash-")) return last;                    /* a crash this session, already reported */
    unsigned long code = !strncmp(msg, "exit ", 5) ? strtoul(msg + 5, 0, 10) : 0;
    int w32_crash_caught(void), start = code == 0x4641494cul && w32_crash_caught();   /* 'FAIL' (x86 00417c2b): a step of the start-up failed, here by an error the game's own handler caught; it quits without a word */
    if (code < 0xC0000000ul && !start) return 0;
    char why[200];
    if (start) snprintf(why, sizeof why, "The game could not start: an error in its start-up, which it caught, and then it quit. The error is under ERRORS SWALLOWED.");
    else snprintf(why, sizeof why, "The game ended with Windows exception %#lx.", code);
    return w32_crash_report("crash", why, 0, 0);
}
#endif
#pragma clang diagnostic pop
