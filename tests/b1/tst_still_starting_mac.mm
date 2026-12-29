#import "tst_still_starting_mac.h"

#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>

namespace {

NSButton* find(NSView* in, NSString* title) {
    if ([in isKindOfClass:[NSButton class]] && [[static_cast<NSButton*>(in) title] isEqualToString:title]) return static_cast<NSButton*>(in);
    for (NSView* v in [in subviews])
        if (NSButton* b = find(v, title)) return b;
    return nil;
}

void send(AEEventClass kind, AEEventID what, const std::string* link) {
    @autoreleasepool {
        NSAppleEventDescriptor* to = [NSAppleEventDescriptor descriptorWithProcessIdentifier:[[NSProcessInfo processInfo] processIdentifier]];
        NSAppleEventDescriptor* event = [NSAppleEventDescriptor appleEventWithEventClass:kind
                                                                                 eventID:what
                                                                        targetDescriptor:to
                                                                                returnID:kAutoGenerateReturnID
                                                                           transactionID:kAnyTransactionID];
        if (link != nullptr)
            [event setParamDescriptor:[NSAppleEventDescriptor descriptorWithString:[NSString stringWithUTF8String:link->c_str()]]
                           forKeyword:keyDirectObject];
        NSError* fault = nil;
        [event sendEventWithOptions:NSAppleEventSendNoReply timeout:5 error:&fault];
        if (fault != nil) NSLog(@"not sent: %@", fault);
    }
}

}  // namespace

bool macHasScreen() {
    const CFDictionaryRef session = CGSessionCopyCurrentDictionary();
    if (session == nullptr) return false;
    CFRelease(session);
    return true;
}

int macWindows() {
    __block int n = 0;
    dispatch_sync(dispatch_get_main_queue(), ^{
        // One that hangs on another is a part of its frame (macOS 26 and later).
        for (NSWindow* w in [NSApp windows]) n += [w isVisible] && [w parentWindow] == nil ? 1 : 0;
    });
    return n;
}

bool pressMac(const std::string& button) {
    __block bool pressed = false;
    dispatch_sync(dispatch_get_main_queue(), ^{
        for (NSWindow* w in [NSApp windows]) {
            if (![w isVisible]) continue;
            NSButton* b = find([w contentView], [NSString stringWithUTF8String:button.c_str()]);
            if (b == nil) continue;
            [b performClick:nil];
            pressed = true;
        }
    });
    return pressed;
}

void sendMacLink(const std::string& url) { send(kInternetEventClass, kAEGetURL, &url); }
void sendMacQuit() { send(kCoreEventClass, kAEQuitApplication, nullptr); }
