#import "lotion/platform.hpp"
#import "macos_renderer.hpp"

#import <Cocoa/Cocoa.h>

#include <dlfcn.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lotion {
class MacOSWindow;
}

namespace {

lotion::Modifiers nsev_modifiers(NSEventModifierFlags flags) {
    lotion::Modifiers m{};
    m.shift = (flags & NSEventModifierFlagShift) != 0;
    m.ctrl = (flags & NSEventModifierFlagControl) != 0;
    m.alt = (flags & NSEventModifierFlagOption) != 0;
    m.super_key = (flags & NSEventModifierFlagCommand) != 0;
    return m;
}

lotion::KeyCode mac_vk_to_keycode(unsigned short keyCode) {
    using K = lotion::KeyCode;
    switch (keyCode) {
        case 0x00: return K::A;
        case 0x0B: return K::B;
        case 0x08: return K::C;
        case 0x02: return K::D;
        case 0x0E: return K::E;
        case 0x03: return K::F;
        case 0x05: return K::G;
        case 0x04: return K::H;
        case 0x22: return K::I;
        case 0x26: return K::J;
        case 0x28: return K::K;
        case 0x25: return K::L;
        case 0x2E: return K::M;
        case 0x2D: return K::N;
        case 0x1F: return K::O;
        case 0x23: return K::P;
        case 0x0C: return K::Q;
        case 0x0F: return K::R;
        case 0x01: return K::S;
        case 0x11: return K::T;
        case 0x20: return K::U;
        case 0x09: return K::V;
        case 0x0D: return K::W;
        case 0x07: return K::X;
        case 0x10: return K::Y;
        case 0x06: return K::Z;
        case 0x1D: return K::Digit0;
        case 0x12: return K::Digit1;
        case 0x13: return K::Digit2;
        case 0x14: return K::Digit3;
        case 0x15: return K::Digit4;
        case 0x17: return K::Digit5;
        case 0x16: return K::Digit6;
        case 0x1A: return K::Digit7;
        case 0x1C: return K::Digit8;
        case 0x19: return K::Digit9;
        case 0x35: return K::Escape;
        case 0x24:
        case 0x4C: return K::Enter;
        case 0x30: return K::Tab;
        case 0x33: return K::Backspace;
        case 0x75: return K::Delete;
        case 0x72: return K::Insert;
        case 0x7B: return K::Left;
        case 0x7C: return K::Right;
        case 0x7E: return K::Up;
        case 0x7D: return K::Down;
        case 0x73: return K::Home;
        case 0x77: return K::End;
        case 0x74: return K::PageUp;
        case 0x79: return K::PageDown;
        case 0x31: return K::Space;
        case 0x45: return K::Plus;
        case 0x1B:
        case 0x4E: return K::Minus;
        case 0x18: return K::Equal;
        case 0x2B: return K::Comma;
        case 0x2F: return K::Period;
        case 0x2C: return K::Slash;
        case 0x2A: return K::Backslash;
        case 0x29: return K::Semicolon;
        case 0x27: return K::Quote;
        case 0x21: return K::LeftBracket;
        case 0x1E: return K::RightBracket;
        case 0x32: return K::Grave;
        case 0x7A: return K::F1;
        case 0x78: return K::F2;
        case 0x63: return K::F3;
        case 0x76: return K::F4;
        case 0x60: return K::F5;
        case 0x61: return K::F6;
        case 0x62: return K::F7;
        case 0x64: return K::F8;
        case 0x65: return K::F9;
        case 0x6D: return K::F10;
        case 0x67: return K::F11;
        case 0x6F: return K::F12;
        default:   return K::Unknown;
    }
}

NSCursor* cursor_for_shape(lotion::CursorShape shape) {
    switch (shape) {
        case lotion::CursorShape::IBeam:    return [NSCursor IBeamCursor];
        case lotion::CursorShape::Hand:     return [NSCursor pointingHandCursor];
        case lotion::CursorShape::ResizeWE: return [NSCursor resizeLeftRightCursor];
        case lotion::CursorShape::ResizeNS: return [NSCursor resizeUpDownCursor];
        case lotion::CursorShape::Arrow:
        default:                            return [NSCursor arrowCursor];
    }
}

} // namespace

@interface LotionView : NSView <NSWindowDelegate>
@property (nonatomic, assign) lotion::MacOSWindow* owner;
@property (nonatomic, assign) lotion::CursorShape currentCursor;
@end

namespace lotion {

class MacOSWindow final : public PlatformWindow {
public:
    MacOSWindow() = default;
    ~MacOSWindow() override {
        destroy();
    }

    bool create(const WindowConfig& config, WindowCallbacks callbacks) override {
        callbacks_ = std::move(callbacks);

        @autoreleasepool {
            [NSApplication sharedApplication];
            [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
            setup_menu_bar();

            const NSRect frame = NSMakeRect(0, 0, config.width, config.height);
            const NSWindowStyleMask mask =
                NSWindowStyleMaskTitled |
                NSWindowStyleMaskClosable |
                NSWindowStyleMaskMiniaturizable |
                NSWindowStyleMaskResizable;

            window_ = [[NSWindow alloc] initWithContentRect:frame
                                                  styleMask:mask
                                                    backing:NSBackingStoreBuffered
                                                      defer:NO];
            if (!window_) {
                return false;
            }

            [window_ center];
            [window_ setAcceptsMouseMovedEvents:YES];
            [window_ setReleasedWhenClosed:NO];

            view_ = [[LotionView alloc] initWithFrame:frame];
            view_.owner = this;
            view_.currentCursor = CursorShape::Arrow;
            [view_ registerForDraggedTypes:@[NSPasteboardTypeFileURL]];

            [window_ setContentView:view_];
            [window_ setDelegate:view_];
            [window_ makeFirstResponder:view_];

            set_title(config.title);
            set_dark_titlebar(config.dark_titlebar, config.titlebar_color);

            dpi_scale_ = static_cast<float>([window_ backingScaleFactor]);
            if (dpi_scale_ < 0.5f) {
                dpi_scale_ = 1.0f;
            }
            const NSSize logical = [view_ bounds].size;
            physical_width_ = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(logical.width * dpi_scale_)));
            physical_height_ = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(logical.height * dpi_scale_)));

            if (!renderer_.initialize(physical_width_, physical_height_, dpi_scale_)) {
                destroy();
                return false;
            }

            update_timer();
            [window_ makeKeyAndOrderFront:nil];
            [NSApp activateIgnoringOtherApps:YES];

            if (callbacks_.on_resize) {
                callbacks_.on_resize(make_resize_event());
            }
            return true;
        }
    }

    int run() override {
        @autoreleasepool {
            [NSApp run];
        }
        return 0;
    }

    void request_redraw() override {
        if (view_) {
            [view_ setNeedsDisplay:YES];
        }
    }

    void request_close() override {
        if (window_) {
            [window_ performClose:nil];
        }
    }

    void set_title(std::string_view utf8_title) override {
        if (!window_) {
            return;
        }
        @autoreleasepool {
            NSString* str = [[NSString alloc] initWithBytes:utf8_title.data()
                                                     length:utf8_title.size()
                                                   encoding:NSUTF8StringEncoding];
            [window_ setTitle:str ? str : @"Lotion"];
        }
    }

    void set_dark_titlebar(bool enabled, Color caption_color) override {
        if (!window_) {
            return;
        }
        @autoreleasepool {
            if (@available(macOS 10.14, *)) {
                NSAppearanceName name = enabled ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua;
                [window_ setAppearance:[NSAppearance appearanceNamed:name]];
            }
            [window_ setTitlebarAppearsTransparent:YES];
            [window_ setBackgroundColor:[NSColor colorWithSRGBRed:caption_color.rf()
                                                            green:caption_color.gf()
                                                             blue:caption_color.bf()
                                                            alpha:1.0]];
        }
    }

    void set_cursor(CursorShape shape) override {
        if (view_) {
            view_.currentCursor = shape;
            [cursor_for_shape(shape) set];
        }
    }

    void set_animation_active(bool active) override {
        if (animation_active_ == active) {
            return;
        }
        animation_active_ = active;
        update_timer();
    }

    Size client_size() const override {
        return Size{
            static_cast<float>(physical_width_) / dpi_scale_,
            static_cast<float>(physical_height_) / dpi_scale_
        };
    }

    float dpi_scale() const override {
        return dpi_scale_;
    }

    Renderer* renderer() override {
        return &renderer_;
    }

    std::string get_clipboard_utf8() const override {
        @autoreleasepool {
            NSString* text = [[NSPasteboard generalPasteboard] stringForType:NSPasteboardTypeString];
            if (!text) {
                return {};
            }
            const char* utf8 = [text UTF8String];
            return utf8 ? std::string(utf8) : std::string{};
        }
    }

    bool set_clipboard_utf8(std::string_view utf8) override {
        @autoreleasepool {
            NSString* str = [[NSString alloc] initWithBytes:utf8.data()
                                                     length:utf8.size()
                                                   encoding:NSUTF8StringEncoding];
            if (!str) {
                return false;
            }
            NSPasteboard* pb = [NSPasteboard generalPasteboard];
            [pb clearContents];
            return [pb setString:str forType:NSPasteboardTypeString] == YES;
        }
    }

    std::optional<std::string> open_file_dialog(std::string_view title) override {
        @autoreleasepool {
            NSOpenPanel* panel = [NSOpenPanel openPanel];
            [panel setCanChooseFiles:YES];
            [panel setCanChooseDirectories:NO];
            [panel setAllowsMultipleSelection:NO];
            if (!title.empty()) {
                NSString* t = [[NSString alloc] initWithBytes:title.data()
                                                       length:title.size()
                                                     encoding:NSUTF8StringEncoding];
                [panel setTitle:t];
            }
            if ([panel runModal] == NSModalResponseOK) {
                NSURL* url = [[panel URLs] firstObject];
                if (url && [url path]) {
                    return std::string([[url path] UTF8String]);
                }
            }
            return std::nullopt;
        }
    }

    std::optional<std::string> save_file_dialog(std::string_view title,
                                                std::string_view default_name) override {
        @autoreleasepool {
            NSSavePanel* panel = [NSSavePanel savePanel];
            if (!title.empty()) {
                NSString* t = [[NSString alloc] initWithBytes:title.data()
                                                       length:title.size()
                                                     encoding:NSUTF8StringEncoding];
                [panel setTitle:t];
            }
            if (!default_name.empty()) {
                NSString* n = [[NSString alloc] initWithBytes:default_name.data()
                                                       length:default_name.size()
                                                     encoding:NSUTF8StringEncoding];
                [panel setNameFieldStringValue:n];
            }
            if ([panel runModal] == NSModalResponseOK) {
                NSURL* url = [panel URL];
                if (url && [url path]) {
                    return std::string([[url path] UTF8String]);
                }
            }
            return std::nullopt;
        }
    }

    std::optional<std::string> open_folder_dialog(std::string_view title) override {
        @autoreleasepool {
            NSOpenPanel* panel = [NSOpenPanel openPanel];
            [panel setCanChooseFiles:NO];
            [panel setCanChooseDirectories:YES];
            [panel setAllowsMultipleSelection:NO];
            if (!title.empty()) {
                NSString* t = [[NSString alloc] initWithBytes:title.data()
                                                       length:title.size()
                                                     encoding:NSUTF8StringEncoding];
                [panel setTitle:t];
            }
            if ([panel runModal] == NSModalResponseOK) {
                NSURL* url = [[panel URLs] firstObject];
                if (url && [url path]) {
                    return std::string([[url path] UTF8String]);
                }
            }
            return std::nullopt;
        }
    }

    // Captures the whole window as macOS presents it (native titlebar, traffic lights,
    // rounded corners and drop shadow), like a Cmd+Shift+4, Space window screenshot.
    bool capture_screenshot(const std::string& utf8_path) override {
        if (!window_ || !view_ || utf8_path.empty()) {
            return false;
        }
        @autoreleasepool {
            [window_ displayIfNeeded];

            NSBitmapImageRep* rep = capture_window_server_image();
            if (!rep) {
                rep = capture_view_image([[window_ contentView] superview]);
            }
            if (!rep) {
                rep = capture_view_image(view_);
            }
            if (!rep) {
                NSLog(@"lotion: screenshot capture failed");
                return false;
            }
            NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
            NSString* path = [NSString stringWithUTF8String:utf8_path.c_str()];
            if (!png || !path || [png writeToFile:path atomically:YES] != YES) {
                NSLog(@"lotion: could not write screenshot to %@", path);
                return false;
            }
            return true;
        }
    }

    // Internal hooks invoked by LotionView
    void on_draw(CGContextRef ctx) {
        renderer_.set_context(ctx);
        if (callbacks_.on_paint) {
            callbacks_.on_paint(renderer_);
        }
        renderer_.set_context(nullptr);
    }

    void on_resize_or_scale() {
        if (!window_ || !view_) {
            return;
        }
        dpi_scale_ = std::max(0.5f, static_cast<float>([window_ backingScaleFactor]));
        const NSSize logical = [view_ bounds].size;
        physical_width_ = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(logical.width * dpi_scale_)));
        physical_height_ = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(logical.height * dpi_scale_)));
        renderer_.resize(physical_width_, physical_height_, dpi_scale_);
        if (callbacks_.on_resize) {
            callbacks_.on_resize(make_resize_event());
        }
        request_redraw();
    }

    void on_timer_fire() {
        if (callbacks_.on_tick) {
            callbacks_.on_tick(monotonic_seconds());
        }
    }

    void on_key_event(const KeyEvent& ev) {
        if (callbacks_.on_key) {
            callbacks_.on_key(ev);
        }
    }

    void on_mouse_event(const MouseEvent& ev) {
        if (callbacks_.on_mouse) {
            callbacks_.on_mouse(ev);
        }
    }

    void on_file_drop(const FileDropEvent& ev) {
        if (callbacks_.on_file_drop) {
            callbacks_.on_file_drop(ev);
        }
    }

    void on_focus_change(bool focused) {
        if (callbacks_.on_focus) {
            callbacks_.on_focus(focused);
        }
    }

    bool on_close_requested() {
        if (callbacks_.on_close_request) {
            return callbacks_.on_close_request();
        }
        return true;
    }

private:
    // Composited window image from the WindowServer. An app may always capture its own
    // windows without Screen Recording permission. CGWindowListCreateImage is marked
    // obsolete in the macOS 15 SDK, so it is resolved at runtime; when it is missing,
    // the caller falls back to drawing the window's frame view.
    NSBitmapImageRep* capture_window_server_image() const {
        using CreateImageFn = CGImageRef (*)(CGRect, uint32_t, uint32_t, uint32_t);
        static const auto create_image =
            reinterpret_cast<CreateImageFn>(dlsym(RTLD_DEFAULT, "CGWindowListCreateImage"));
        if (!create_image || [window_ windowNumber] <= 0) {
            return nil;
        }
        constexpr uint32_t kListOptionIncludingWindow = 1u << 3; // kCGWindowListOptionIncludingWindow
        constexpr uint32_t kImageBestResolution = 1u << 3;       // kCGWindowImageBestResolution
        CGImageRef image = create_image(CGRectNull,
                                        kListOptionIncludingWindow,
                                        static_cast<uint32_t>([window_ windowNumber]),
                                        kImageBestResolution);
        if (!image) {
            return nil;
        }
        const NSSize frame = [window_ frame].size;
        const bool plausible = CGImageGetWidth(image) >= static_cast<size_t>(frame.width) &&
                               CGImageGetHeight(image) >= static_cast<size_t>(frame.height);
        NSBitmapImageRep* rep = plausible ? [[NSBitmapImageRep alloc] initWithCGImage:image] : nil;
        CGImageRelease(image);
        return rep;
    }

    static NSBitmapImageRep* capture_view_image(NSView* view) {
        if (!view) {
            return nil;
        }
        const NSRect bounds = [view bounds];
        NSBitmapImageRep* rep = [view bitmapImageRepForCachingDisplayInRect:bounds];
        if (rep) {
            [view cacheDisplayInRect:bounds toBitmapImageRep:rep];
        }
        return rep;
    }

    void setup_menu_bar() {
        NSMenu* mainMenu = [[NSMenu alloc] init];

        NSMenuItem* appItem = [[NSMenuItem alloc] init];
        NSMenu* appMenu = [[NSMenu alloc] initWithTitle:@"Lotion"];
        [appMenu addItemWithTitle:@"Quit Lotion"
                           action:@selector(terminate:)
                    keyEquivalent:@"q"];
        [appItem setSubmenu:appMenu];
        [mainMenu addItem:appItem];

        [NSApp setMainMenu:mainMenu];
    }

    void update_timer() {
        if (timer_) {
            [timer_ invalidate];
            timer_ = nil;
        }
        const NSTimeInterval interval = animation_active_ ? (1.0 / 60.0) : 0.5;
        timer_ = [NSTimer scheduledTimerWithTimeInterval:interval
                                                 repeats:YES
                                                   block:^(NSTimer* /*t*/) {
                                                       this->on_timer_fire();
                                                   }];
    }

    ResizeEvent make_resize_event() const {
        ResizeEvent ev{};
        ev.physical_width = physical_width_;
        ev.physical_height = physical_height_;
        ev.dpi_scale = dpi_scale_;
        ev.width = static_cast<uint32_t>(std::lround(static_cast<float>(physical_width_) / dpi_scale_));
        ev.height = static_cast<uint32_t>(std::lround(static_cast<float>(physical_height_) / dpi_scale_));
        return ev;
    }

    void destroy() {
        if (timer_) {
            [timer_ invalidate];
            timer_ = nil;
        }
        renderer_.shutdown();
        if (window_) {
            [window_ setDelegate:nil];
            [window_ close];
            window_ = nil;
        }
        view_ = nil;
    }

    NSWindow* window_ = nil;
    LotionView* view_ = nil;
    NSTimer* timer_ = nil;

    bool animation_active_ = false;
    uint32_t physical_width_ = 1280;
    uint32_t physical_height_ = 800;
    float dpi_scale_ = 1.0f;

    WindowCallbacks callbacks_{};
    MacOSRenderer renderer_{};
};

} // namespace lotion

@implementation LotionView {
    NSTrackingArea* _trackingArea;
}

- (BOOL)isFlipped {
    return YES;
}

- (BOOL)acceptsFirstResponder {
    return YES;
}

- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_trackingArea) {
        [self removeTrackingArea:_trackingArea];
    }
    const NSTrackingAreaOptions opts =
        NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited |
        NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect;
    _trackingArea = [[NSTrackingArea alloc] initWithRect:self.bounds
                                                 options:opts
                                                   owner:self
                                                userInfo:nil];
    [self addTrackingArea:_trackingArea];
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    if (!self.owner) {
        return;
    }
    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
    if (ctx) {
        self.owner->on_draw(ctx);
    }
}

- (void)keyDown:(NSEvent*)event {
    if (!self.owner) {
        return;
    }
    const lotion::Modifiers mods = nsev_modifiers(event.modifierFlags);

    lotion::KeyEvent kev{};
    kev.key = mac_vk_to_keycode(event.keyCode);
    kev.mods = mods;
    kev.pressed = true;
    kev.repeat = event.isARepeat == YES;
    kev.is_text_input = false;
    self.owner->on_key_event(kev);

    // Dispatch printable UTF-8 characters when no command/control shortcut modifier is held
    if (!mods.super_key && !mods.ctrl) {
        NSString* chars = event.characters;
        if (chars && chars.length > 0) {
            const unichar first = [chars characterAtIndex:0];
            if (first >= 0x20 && first != 0x7F && !(first >= 0xF700 && first <= 0xF8FF)) {
                const char* utf8 = [chars UTF8String];
                if (utf8 && utf8[0] != '\0') {
                    lotion::KeyEvent tev{};
                    tev.key = lotion::KeyCode::Unknown;
                    tev.mods = mods;
                    tev.pressed = true;
                    tev.repeat = event.isARepeat == YES;
                    tev.is_text_input = true;
                    tev.text = utf8;
                    self.owner->on_key_event(tev);
                }
            }
        }
    }
}

- (void)keyUp:(NSEvent*)event {
    if (!self.owner) {
        return;
    }
    lotion::KeyEvent kev{};
    kev.key = mac_vk_to_keycode(event.keyCode);
    kev.mods = nsev_modifiers(event.modifierFlags);
    kev.pressed = false;
    kev.is_text_input = false;
    self.owner->on_key_event(kev);
}

- (lotion::MouseEvent)makeMouseEvent:(NSEvent*)event
                                type:(lotion::MouseEventType)type
                              button:(lotion::MouseButton)button {
    const NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
    lotion::MouseEvent mev{};
    mev.type = type;
    mev.button = button;
    mev.x = static_cast<float>(pt.x);
    mev.y = static_cast<float>(pt.y);
    mev.mods = nsev_modifiers(event.modifierFlags);
    if (type == lotion::MouseEventType::Down) {
        mev.click_count = std::clamp<int>(static_cast<int>(event.clickCount), 1, 3);
    }
    return mev;
}

- (void)mouseDown:(NSEvent*)event {
    if (self.owner) {
        self.owner->on_mouse_event([self makeMouseEvent:event type:lotion::MouseEventType::Down button:lotion::MouseButton::Left]);
    }
}

- (void)mouseUp:(NSEvent*)event {
    if (self.owner) {
        self.owner->on_mouse_event([self makeMouseEvent:event type:lotion::MouseEventType::Up button:lotion::MouseButton::Left]);
    }
}

- (void)rightMouseDown:(NSEvent*)event {
    if (self.owner) {
        self.owner->on_mouse_event([self makeMouseEvent:event type:lotion::MouseEventType::Down button:lotion::MouseButton::Right]);
    }
}

- (void)rightMouseUp:(NSEvent*)event {
    if (self.owner) {
        self.owner->on_mouse_event([self makeMouseEvent:event type:lotion::MouseEventType::Up button:lotion::MouseButton::Right]);
    }
}

- (void)otherMouseDown:(NSEvent*)event {
    if (self.owner) {
        self.owner->on_mouse_event([self makeMouseEvent:event type:lotion::MouseEventType::Down button:lotion::MouseButton::Middle]);
    }
}

- (void)otherMouseUp:(NSEvent*)event {
    if (self.owner) {
        self.owner->on_mouse_event([self makeMouseEvent:event type:lotion::MouseEventType::Up button:lotion::MouseButton::Middle]);
    }
}

- (void)mouseMoved:(NSEvent*)event {
    if (self.owner) {
        self.owner->on_mouse_event([self makeMouseEvent:event type:lotion::MouseEventType::Move button:lotion::MouseButton::None]);
    }
}

- (void)mouseDragged:(NSEvent*)event {
    if (self.owner) {
        self.owner->on_mouse_event([self makeMouseEvent:event type:lotion::MouseEventType::Move button:lotion::MouseButton::Left]);
    }
}

- (void)mouseExited:(NSEvent*)event {
    if (self.owner) {
        self.owner->on_mouse_event([self makeMouseEvent:event type:lotion::MouseEventType::Leave button:lotion::MouseButton::None]);
    }
}

- (void)scrollWheel:(NSEvent*)event {
    if (!self.owner) {
        return;
    }
    lotion::MouseEvent mev = [self makeMouseEvent:event type:lotion::MouseEventType::Wheel button:lotion::MouseButton::None];
    if (event.hasPreciseScrollingDeltas) {
        mev.wheel_dx = static_cast<float>(event.scrollingDeltaX) / 12.0f;
        mev.wheel_dy = static_cast<float>(event.scrollingDeltaY) / 12.0f;
    } else {
        mev.wheel_dx = static_cast<float>(event.scrollingDeltaX);
        mev.wheel_dy = static_cast<float>(event.scrollingDeltaY);
    }
    self.owner->on_mouse_event(mev);
}

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    (void)sender;
    return NSDragOperationCopy;
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    if (!self.owner) {
        return NO;
    }
    NSPasteboard* pb = [sender draggingPasteboard];
    NSArray<NSURL*>* urls = [pb readObjectsForClasses:@[[NSURL class]]
                                              options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}];
    lotion::FileDropEvent dev{};
    for (NSURL* url in urls) {
        if ([url path]) {
            dev.paths.emplace_back([[url path] UTF8String]);
        }
    }
    if (!dev.paths.empty()) {
        self.owner->on_file_drop(dev);
        return YES;
    }
    return NO;
}

- (void)windowDidResize:(NSNotification*)notification {
    (void)notification;
    if (self.owner) self.owner->on_resize_or_scale();
}

- (void)windowDidChangeBackingProperties:(NSNotification*)notification {
    (void)notification;
    if (self.owner) self.owner->on_resize_or_scale();
}

- (void)windowDidBecomeKey:(NSNotification*)notification {
    (void)notification;
    if (self.owner) self.owner->on_focus_change(true);
}

- (void)windowDidResignKey:(NSNotification*)notification {
    (void)notification;
    if (self.owner) self.owner->on_focus_change(false);
}

- (BOOL)windowShouldClose:(NSWindow*)sender {
    (void)sender;
    if (self.owner && !self.owner->on_close_requested()) {
        return NO;
    }
    [NSApp terminate:nil];
    return YES;
}

@end

namespace lotion {

std::unique_ptr<PlatformWindow> create_platform_window() {
    return std::make_unique<MacOSWindow>();
}

} // namespace lotion
