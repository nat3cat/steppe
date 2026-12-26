// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#import <AppKit/AppKit.h>
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <iterator>
#include <map>
#include <utility>
#include <vector>
#include "editor_platform.h"
#include "supple/clap/editor_keys.h"

namespace {
// A key press as the editor-keys extension has it. A key with a place and no character by its
// hardware code, any other by the character it types alone.
supple::host::Instance::EditorKey editorKey(NSEvent* event) {
    static const std::map<unsigned short, std::uint32_t> kByCode = {
        {0x24, 13},   {0x30, 9},    {0x31, 32},   {0x33, 8},    {0x35, 27},   {0x75, 127},
        {0x7A, 0x3A}, {0x78, 0x3B}, {0x63, 0x3C}, {0x76, 0x3D}, {0x60, 0x3E}, {0x61, 0x3F},
        {0x62, 0x40}, {0x64, 0x41}, {0x65, 0x42}, {0x6D, 0x43}, {0x67, 0x44}, {0x6F, 0x45},
        {0x72, 0x49}, {0x73, 0x4A}, {0x74, 0x4B}, {0x77, 0x4D}, {0x79, 0x4E}, {0x7C, 0x4F},
        {0x7B, 0x50}, {0x7D, 0x51}, {0x7E, 0x52}, {0x4B, 0x54}, {0x43, 0x55}, {0x4E, 0x56},
        {0x45, 0x57}, {0x4C, 0x58}, {0x53, 0x59}, {0x54, 0x5A}, {0x55, 0x5B}, {0x56, 0x5C},
        {0x57, 0x5D}, {0x58, 0x5E}, {0x59, 0x5F}, {0x5B, 0x60}, {0x5C, 0x61}, {0x52, 0x62},
        {0x41, 0x63}};
    constexpr unsigned short kCharacters[] = {0x24, 0x30, 0x31, 0x33, 0x35, 0x75};
    supple::host::Instance::EditorKey out;
    const auto known = kByCode.find(event.keyCode);
    if (known != kByCode.end()) {
        const bool character = std::find(std::begin(kCharacters), std::end(kCharacters),
                                         event.keyCode) != std::end(kCharacters);
        out.key = known->second | (character ? 0u : std::uint32_t{CLAP_SUPPLE_KEY_USAGE});
    } else if (NSString* typed = [event charactersByApplyingModifiers:0]; typed.length > 0) {
        out.key = [typed characterAtIndex:0];
    }
    const NSEventModifierFlags held = event.modifierFlags;
    if (held & NSEventModifierFlagShift) out.modifiers |= CLAP_SUPPLE_KEY_SHIFT;
    if (held & NSEventModifierFlagControl) out.modifiers |= CLAP_SUPPLE_KEY_CTRL;
    if (held & NSEventModifierFlagOption) out.modifiers |= CLAP_SUPPLE_KEY_ALT;
    if (held & NSEventModifierFlagCommand) out.modifiers |= CLAP_SUPPLE_KEY_SUPER;
    return out;
}
}  // namespace

// The last place a key press comes to when no view has taken it; NSWindow's own answer is a
// beep.
@interface SuppleEditorWindow : NSWindow {
  @public
    std::vector<supple::host::Instance::EditorKey> keys;
}
@end
@implementation SuppleEditorWindow
- (void)keyDown:(NSEvent*)event {
    if (keys.size() < supple::host::Instance::EditorRequests::kMaxKeys)
        keys.push_back(editorKey(event));
}
@end

@interface SuppleEditorDelegate : NSObject <NSWindowDelegate>
@property(nonatomic) BOOL closed;
@property(nonatomic) BOOL resized;
@end
@implementation SuppleEditorDelegate
- (BOOL)windowShouldClose:(NSWindow*)sender {
    (void)sender;
    self.closed = YES;
    return NO;
}
- (void)windowDidResize:(NSNotification*)notification {
    (void)notification;
    self.resized = YES;
}
@end

namespace supple::host {
Status initializeEditorPlatform() { return {}; }
namespace {
void fdReady(CFFileDescriptorRef, CFOptionFlags, void*) {
    // Wake nextEvent after its run loop services an IPC descriptor. No timer poll.
    [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                        location:NSZeroPoint
                                   modifierFlags:0
                                       timestamp:0
                                    windowNumber:0
                                         context:nil
                                         subtype:0
                                           data1:0
                                           data2:0]
             atStart:YES];
}
}  // namespace
int waitEditorEvents(std::span<WaitItem> items, int timeoutMs) {
    // Headless bridges do not initialize AppKit or require a display.
    if (!NSApp) return waitFor(items, timeoutMs);
    @autoreleasepool {
        for (int n = 0; n < 64; ++n) {
            NSEvent* pending = [NSApp nextEventMatchingMask:NSEventMaskAny
                                                  untilDate:[NSDate distantPast]
                                                     inMode:NSDefaultRunLoopMode
                                                    dequeue:YES];
            if (!pending) break;
            [NSApp sendEvent:pending];
        }
        [NSApp updateWindows];
        const int ready = waitFor(items, 0);
        if (ready != 0) return ready;
        std::vector<CFFileDescriptorRef> descriptors;
        std::vector<CFRunLoopSourceRef> sources;
        std::map<int, short> watched;
        for (const auto& item : items) watched[item.source.fd()] |= item.events;
        auto cleanup = [&] {
            for (auto source : sources) {
                CFRunLoopRemoveSource(CFRunLoopGetCurrent(), source, kCFRunLoopCommonModes);
                CFRelease(source);
            }
            for (auto fd : descriptors) {
                CFFileDescriptorInvalidate(fd);
                CFRelease(fd);
            }
        };
        for (const auto& [fd, events] : watched) {
            auto descriptor =
                CFFileDescriptorCreate(kCFAllocatorDefault, fd, false, fdReady, nullptr);
            if (!descriptor) {
                cleanup();
                errno = ENOMEM;
                return -1;
            }
            descriptors.push_back(descriptor);
            auto source = CFFileDescriptorCreateRunLoopSource(kCFAllocatorDefault, descriptor, 0);
            if (!source) {
                cleanup();
                errno = ENOMEM;
                return -1;
            }
            sources.push_back(source);
            CFRunLoopAddSource(CFRunLoopGetCurrent(), source, kCFRunLoopCommonModes);
            CFFileDescriptorEnableCallBacks(
                descriptor, ((events & kWaitRead) ? kCFFileDescriptorReadCallBack : 0) |
                                ((events & kWaitWrite) ? kCFFileDescriptorWriteCallBack : 0));
        }
        NSDate* until =
            timeoutMs < 0
                ? [NSDate distantFuture]
                : [NSDate dateWithTimeIntervalSinceNow:static_cast<double>(timeoutMs) / 1000.0];
        NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                            untilDate:until
                                               inMode:NSDefaultRunLoopMode
                                              dequeue:YES];
        if (event) [NSApp sendEvent:event];
        [NSApp updateWindows];
        cleanup();
        return waitFor(items, 0);
    }
}
struct FloatingEditorWindow::State {
    SuppleEditorWindow* window = nil;
    std::uint32_t ownerWindowNumber = 0;
    SuppleEditorDelegate* delegate = nil;
};
FloatingEditorWindow::FloatingEditorWindow() : state_(std::make_unique<State>()) {}
Result<std::unique_ptr<FloatingEditorWindow>> FloatingEditorWindow::create(std::string_view title) {
    @autoreleasepool {
        if (!NSApp) {
            [NSApplication sharedApplication];
            [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
            [NSApp finishLaunching];
        }
        auto result = std::unique_ptr<FloatingEditorWindow>(new FloatingEditorWindow);
        auto& s = *result->state_;
        s.window = [[SuppleEditorWindow alloc]
            initWithContentRect:NSMakeRect(0, 0, 640, 400)
                      styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                        backing:NSBackingStoreBuffered
                          defer:NO];
        if (!s.window)
            return Error("host.editor.window", "cannot create the bridge editor window", "/editor",
                         "open an interactive desktop session and retry");
        s.window.releasedWhenClosed = NO;
        s.window.title = [[NSString alloc] initWithBytes:title.data()
                                                  length:title.size()
                                                encoding:NSUTF8StringEncoding];
        s.window.level = NSNormalWindowLevel;
        s.delegate = [SuppleEditorDelegate new];
        s.window.delegate = s.delegate;
        [s.window center];
        return result;
    }
}
FloatingEditorWindow::~FloatingEditorWindow() {
    @autoreleasepool {
        state_->window.delegate = nil;
        [state_->window close];
    }
}
NativeWindow FloatingEditorWindow::parent() const {
    return {NativeWindow::Kind::Cocoa,
            reinterpret_cast<std::uintptr_t>((__bridge void*)state_->window.contentView)};
}
void FloatingEditorWindow::resize(unsigned width, unsigned height, bool resizable) {
    auto style = state_->window.styleMask;
    if (resizable)
        style |= NSWindowStyleMaskResizable;
    else
        style &= ~NSWindowStyleMaskResizable;
    state_->window.styleMask = style;
    [state_->window setContentSize:NSMakeSize(width, height)];
    state_->delegate.resized = NO;
}
bool FloatingEditorWindow::takeResize(unsigned& width, unsigned& height) {
    if (!state_->delegate.resized) return false;
    state_->delegate.resized = NO;
    const auto size = state_->window.contentView.bounds.size;
    width = static_cast<unsigned>(size.width);
    height = static_cast<unsigned>(size.height);
    return true;
}
std::vector<Instance::EditorKey> FloatingEditorWindow::takeKeys() {
    return std::exchange(state_->window->keys, {});
}
void FloatingEditorWindow::show() {
    // Order within the normal level, without activating the bridge or making
    // the editor key. The user can activate it by clicking its native window.
    [state_->window orderWindow:NSWindowAbove relativeTo:state_->ownerWindowNumber];
}
void FloatingEditorWindow::showAbove(std::uint32_t ownerWindowNumber) {
    state_->ownerWindowNumber = ownerWindowNumber;
    show();
}
void FloatingEditorWindow::hide() { [state_->window orderOut:nil]; }
namespace {
// AppKit's origin is the bottom left of the primary display; SDL's and ours is
// the top left. The primary display is the first of NSScreen.screens.
CGFloat primaryDisplayTop() {
    NSScreen* primary = NSScreen.screens.firstObject;
    return primary ? NSMaxY(primary.frame) : 0;
}
}  // namespace
EditorFrame FloatingEditorWindow::frame() const {
    NSWindow* window = state_->window;
    const NSRect content = [window contentRectForFrameRect:window.frame];
    EditorFrame f;
    f.x = static_cast<std::int32_t>(std::lround(content.origin.x));
    f.y = static_cast<std::int32_t>(std::lround(primaryDisplayTop() - NSMaxY(content)));
    f.width = static_cast<std::uint32_t>(std::lround(std::max<CGFloat>(content.size.width, 0)));
    f.height = static_cast<std::uint32_t>(std::lround(std::max<CGFloat>(content.size.height, 0)));
    return f;
}
void FloatingEditorWindow::moveTo(int x, int y) {
    NSWindow* window = state_->window;
    NSRect content = [window contentRectForFrameRect:window.frame];
    content.origin = NSMakePoint(x, primaryDisplayTop() - y - content.size.height);
    [window setFrame:[window frameRectForContentRect:content] display:NO];
}
bool FloatingEditorWindow::closed() const { return state_->delegate.closed; }
}  // namespace supple::host
