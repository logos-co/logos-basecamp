#import "macos_launcher.h"

#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>

#include <cstdlib>

@interface LogosLauncherUrlCatcher : NSObject
@property(nonatomic, copy) NSString* capturedUrl;
- (void)handleGetURLEvent:(NSAppleEventDescriptor*)event
           withReplyEvent:(NSAppleEventDescriptor*)replyEvent;
@end

@implementation LogosLauncherUrlCatcher
- (void)handleGetURLEvent:(NSAppleEventDescriptor*)event
           withReplyEvent:(NSAppleEventDescriptor*)replyEvent {
    (void)replyEvent;
    NSString* urlStr = [[event paramDescriptorForKeyword:keyDirectObject] stringValue];
    if (urlStr != nil && [urlStr length] > 0) {
        self.capturedUrl = urlStr;
    }
}
@end

namespace logos::launcher {

std::optional<std::string> captureMacColdStartUrl(int pollMs) {
    @autoreleasepool {
        NSApplication* app = [NSApplication sharedApplication];
        // Keep the launcher out of the Dock while handing off to `lcn-qt-host` so the user
        // sees only one Dock tile (`lcn-qt-host`'s, `presentation-profile.md` §2.1).
        [app setActivationPolicy:NSApplicationActivationPolicyProhibited];

        LogosLauncherUrlCatcher* catcher = [[LogosLauncherUrlCatcher alloc] init];
        NSAppleEventManager* aem = [NSAppleEventManager sharedAppleEventManager];
        [aem setEventHandler:catcher
                 andSelector:@selector(handleGetURLEvent:withReplyEvent:)
               forEventClass:kInternetEventClass
                  andEventID:kAEGetURL];

        const double seconds = (pollMs > 0 ? static_cast<double>(pollMs) : 50.0) / 1000.0;
        NSDate* deadline = [NSDate dateWithTimeIntervalSinceNow:seconds];
        while (catcher.capturedUrl == nil && [deadline timeIntervalSinceNow] > 0) {
            NSEvent* ev = [app nextEventMatchingMask:NSEventMaskAny
                                           untilDate:deadline
                                              inMode:NSDefaultRunLoopMode
                                             dequeue:YES];
            if (ev != nil) {
                [app sendEvent:ev];
            }
        }

        [aem removeEventHandlerForEventClass:kInternetEventClass andEventID:kAEGetURL];
        if (catcher.capturedUrl != nil && [catcher.capturedUrl length] > 0) {
            const char* utf8 = [catcher.capturedUrl UTF8String];
            if (utf8 != nullptr && utf8[0] != '\0') {
                return std::string(utf8);
            }
        }
        return std::nullopt;
    }
}

void showMacStartupErrorDialog(const std::string& message) {
    const char* noAlert = std::getenv("LOGOS_LAUNCHER_NO_ALERT");
    if (noAlert != nullptr && noAlert[0] != '\0' && std::string(noAlert) != "0") {
        return;
    }
    const char* qpa = std::getenv("QT_QPA_PLATFORM");
    if (qpa != nullptr && std::string(qpa) == "offscreen") {
        return;
    }
    @autoreleasepool {
        NSApplication* app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
        [app activateIgnoringOtherApps:YES];

        NSAlert* alert = [[NSAlert alloc] init];
        [alert setAlertStyle:NSAlertStyleCritical];
        [alert setMessageText:@"Logos Basecamp could not start"];
        NSString* info = [NSString stringWithUTF8String:message.c_str()];
        if (info != nil) {
            [alert setInformativeText:info];
        }
        [alert addButtonWithTitle:@"OK"];
        [alert runModal];
    }
}

}  // namespace logos::launcher
