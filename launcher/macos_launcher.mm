#import "macos_launcher.h"

#import "OwnDaemon.h"

#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <tuple>
#include <utility>

namespace {

// What the main thread and the start's thread share.
struct Shared {
    std::mutex mutex;
    std::condition_variable changed;
    bool runs = false;                // a main thread that takes and shows
    std::vector<std::string> links;
    std::string title, text;          // of the window that the start asks for; no title: none
    int answer = 0;                   // to it: 0 none yet, 1 closed, 2 "Quit"
};
Shared& shared() {
    static Shared s;
    return s;
}

NSString* words(const std::string& s) {
    NSString* made = [NSString stringWithUTF8String:s.c_str()];
    return made != nil ? made : @"";
}

}  // namespace

@interface LogosLauncherEvents : NSObject
- (void)handleGetURLEvent:(NSAppleEventDescriptor*)event withReplyEvent:(NSAppleEventDescriptor*)replyEvent;
- (void)handleQuitEvent:(NSAppleEventDescriptor*)event withReplyEvent:(NSAppleEventDescriptor*)replyEvent;
- (void)answered:(NSButton*)button;
@end

@implementation LogosLauncherEvents
- (void)handleGetURLEvent:(NSAppleEventDescriptor*)event withReplyEvent:(NSAppleEventDescriptor*)replyEvent {
    (void)replyEvent;
    const char* url = [[[event paramDescriptorForKeyword:keyDirectObject] stringValue] UTF8String];
    if (url == nullptr || *url == '\0') return;
    const std::lock_guard lock(shared().mutex);
    shared().links.emplace_back(url);
    shared().changed.notify_all();
}
- (void)handleQuitEvent:(NSAppleEventDescriptor*)event withReplyEvent:(NSAppleEventDescriptor*)replyEvent {
    (void)event;
    (void)replyEvent;
    logos::launcher::askToStop();
}
- (void)answered:(NSButton*)button {
    const std::lock_guard lock(shared().mutex);
    shared().answer = button.tag == 1 ? 2 : 1;
    shared().changed.notify_all();
}
@end

namespace logos::launcher {

int runMacStart(const std::function<int()>& start) {
    @autoreleasepool {
        NSApplication* app = [NSApplication sharedApplication];
        // Keep the launcher out of the Dock while handing off to `lcn-qt-host` so the user
        // sees only one Dock tile (`lcn-qt-host`'s, `presentation-profile.md` §2.1).
        [app setActivationPolicy:NSApplicationActivationPolicyProhibited];
        LogosLauncherEvents* events = [[LogosLauncherEvents alloc] init];
        NSAppleEventManager* aem = [NSAppleEventManager sharedAppleEventManager];
        [aem setEventHandler:events
                 andSelector:@selector(handleGetURLEvent:withReplyEvent:)
               forEventClass:kInternetEventClass
                  andEventID:kAEGetURL];
        [aem setEventHandler:events
                 andSelector:@selector(handleQuitEvent:withReplyEvent:)
               forEventClass:kCoreEventClass
                  andEventID:kAEQuitApplication];
        {
            const std::lock_guard lock(shared().mutex);
            shared().runs = true;
        }
        int result = 1;
        std::atomic<bool> ended{false};
        std::thread work([&] {
            result = start();
            ended = true;
        });
        NSAlert* window = nil;
        while (!ended) {
            @autoreleasepool {
                NSEvent* ev = [app nextEventMatchingMask:NSEventMaskAny
                                               untilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]
                                                  inMode:NSDefaultRunLoopMode
                                                 dequeue:YES];
                if (ev != nil) [app sendEvent:ev];
                std::string title, text;
                {
                    const std::lock_guard lock(shared().mutex);
                    if (shared().answer == 0) std::tie(title, text) = std::tie(shared().title, shared().text);
                }
                if (!title.empty() && window == nil) {
                    // Above the other windows and without the keyboard: the person may be writing in another program.
                    [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
                    window = [[NSAlert alloc] init];
                    [window setAlertStyle:NSAlertStyleInformational];
                    [window setMessageText:words(title)];
                    [window setInformativeText:words(text)];
                    for (NSString* name in @[ @"OK", @"Quit" ]) {
                        NSButton* button = [window addButtonWithTitle:name];
                        button.tag = static_cast<NSInteger>([[window buttons] count]) - 1;
                        button.target = events;
                        button.action = @selector(answered:);
                    }
                    [window layout];
                    NSWindow* panel = [window window];
                    [panel setLevel:NSFloatingWindowLevel];
                    [panel setHidesOnDeactivate:NO];
                    [panel center];
                    [panel orderFrontRegardless];
                } else if (title.empty() && window != nil) {
                    [[window window] orderOut:nil];
                    [window release];
                    window = nil;
                    [app setActivationPolicy:NSApplicationActivationPolicyProhibited];
                }
            }
        }
        work.join();
        {
            const std::lock_guard lock(shared().mutex);
            shared().runs = false;
        }
        [aem removeEventHandlerForEventClass:kInternetEventClass andEventID:kAEGetURL];
        [aem removeEventHandlerForEventClass:kCoreEventClass andEventID:kAEQuitApplication];
        [[window window] orderOut:nil];
        [window release];
        [events release];
        return result;
    }
}

std::vector<std::string> takeMacLinks(int waitMs) {
    std::unique_lock lock(shared().mutex);
    if (shared().runs)
        shared().changed.wait_for(lock, std::chrono::milliseconds(waitMs), [] { return !shared().links.empty(); });
    return std::exchange(shared().links, {});
}

std::optional<bool> showMacStillStarting(const std::string& title, const std::string& text, const std::function<bool()>& over) {
    std::unique_lock lock(shared().mutex);
    if (!shared().runs) return std::nullopt;
    shared().title = title;
    shared().text = text;
    shared().answer = 0;
    while (shared().answer == 0) {
        shared().changed.wait_for(lock, std::chrono::milliseconds(100));
        lock.unlock();
        const bool enough = over();
        lock.lock();
        if (enough) break;
    }
    shared().title.clear();
    return shared().answer == 2;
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
