/* The crash log: the launcher's option and its wording (crash_log.m does the rest). On unless the player turns it off.
 * The launcher keeps the choice in <data>/launcher.plist as "crashLog" = "on" / "off"; CRASH_LOG=0/1 in the environment
 * (a suite's launcher starting a game) overrides it. */
#ifndef CRASH_LOG_H
#define CRASH_LOG_H
#import <AppKit/AppKit.h>

#define CRASHLOG_KEY @"crashLog"
#define CRASHLOG_TOGGLE @"Keep a crash log"
#define CRASHLOG_CAPTION @"If the game stops unexpectedly, a report is saved and shown to you. You can send it to the project or save it " \
    "as a text file. It holds the game and its version, the error and the code that was running, the display settings and mods in use, " \
    "your macOS version and Mac model. Your name, folders, saved game names, computer name and network addresses are taken out. " \
    "Nothing is sent unless you press Send report; sent reports are public on the project's GitHub page."

/* The launcher's row: two choices, the first (on) the default. */
static inline NSArray<NSDictionary *> *crashlog_choices(void)
{
    return @[@{@"value": @"on", @"label": CRASHLOG_TOGGLE, @"note": @"Personal details removed; sent only if you press Send report"},
             @{@"value": @"off", @"label": @"Off", @"note": @"No log is kept or shown"}];
}
static inline BOOL crashlog_pref_on(NSDictionary *saved)
{
    const char *e = getenv("CRASH_LOG");
    if (e && *e) return atoi(e) != 0;
    id v = saved[CRASHLOG_KEY];
    if ([v isKindOfClass:NSNumber.class]) return [v boolValue];
    return ![v isKindOfClass:NSString.class] || ![v isEqualToString:@"off"];
}
/* A launcher whose settings are tiles: the option asked in a sheet, its wording in full and a checkbox. `done` gets
 * the choice (also when it didn't change). */
static inline void crashlog_sheet(NSWindow *window, BOOL on, void (^done)(BOOL on))
{
    NSAlert *a = [NSAlert new]; a.messageText = @"Crash Log"; a.informativeText = CRASHLOG_CAPTION;
    a.showsSuppressionButton = YES; a.suppressionButton.title = CRASHLOG_TOGGLE;
    a.suppressionButton.state = on ? NSControlStateValueOn : NSControlStateValueOff;
    [a addButtonWithTitle:@"Done"];
    void (^finish)(NSModalResponse) = ^(NSModalResponse r) { (void)r; done(a.suppressionButton.state == NSControlStateValueOn); };
    if (window.visible) [a beginSheetModalForWindow:window completionHandler:finish]; else finish([a runModal]);
}
#endif
