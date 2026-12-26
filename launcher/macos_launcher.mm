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

void showMacNotice(const std::string& title, const std::string& text) {
    @autoreleasepool {
        NSApplication* app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
        [app activateIgnoringOtherApps:YES];

        NSAlert* alert = [[NSAlert alloc] init];
        [alert setAlertStyle:NSAlertStyleWarning];
        NSString* head = [NSString stringWithUTF8String:title.c_str()];
        if (head != nil) {
            [alert setMessageText:head];
        }
        NSString* info = [NSString stringWithUTF8String:text.c_str()];
        if (info != nil) {
            [alert setInformativeText:info];
        }
        [alert addButtonWithTitle:@"OK"];
        [alert runModal];
    }
}

}  // namespace logos::launcher
