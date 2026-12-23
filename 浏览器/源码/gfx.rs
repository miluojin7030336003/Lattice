//! Self-drawn graphics backend for the Lattice browser.
//!
//! This module owns the whole rendering stack: a raw RGBA framebuffer, a
//! CoreGraphics bitmap context, CoreText glyph drawing into that buffer, the
//! PPM frame writer used by tests, and a minimal Cocoa window that displays
//! the buffer. There is no HTML, CSS, JavaScript or WebView anywhere.
//!
//! Only system frameworks are used (AppKit, Foundation, CoreGraphics,
//! CoreText); the crate stays dependency-free.

#![allow(non_snake_case, non_upper_case_globals, dead_code)]

use std::ffi::{c_char, c_void, CStr, CString};

type Id = *mut c_void;
type Sel = *mut c_void;

#[repr(C)]
#[derive(Clone, Copy)]
struct CGPoint {
    x: f64,
    y: f64,
}

#[repr(C)]
#[derive(Clone, Copy)]
struct CGSize {
    width: f64,
    height: f64,
}

#[repr(C)]
#[derive(Clone, Copy)]
struct CGRect {
    origin: CGPoint,
    size: CGSize,
}

impl CGRect {
    fn new(x: f64, y: f64, w: f64, h: f64) -> Self {
        Self {
            origin: CGPoint { x, y },
            size: CGSize { width: w, height: h },
        }
    }
}

#[link(name = "AppKit", kind = "framework")]
extern "C" {}
#[link(name = "Foundation", kind = "framework")]
extern "C" {}
#[link(name = "CoreGraphics", kind = "framework")]
extern "C" {}
#[link(name = "CoreText", kind = "framework")]
extern "C" {}

extern "C" {
    fn objc_getClass(name: *const c_char) -> Id;
    fn sel_registerName(name: *const c_char) -> Sel;
    fn objc_msgSend();

    fn CFStringCreateWithBytes(
        alloc: *const c_void,
        bytes: *const u8,
        len: isize,
        enc: u32,
        external: bool,
    ) -> *const c_void;
    fn CFDictionaryCreate(
        alloc: *const c_void,
        keys: *const *const c_void,
        values: *const *const c_void,
        n: isize,
        kcb: *const c_void,
        vcb: *const c_void,
    ) -> *const c_void;
    fn CFAttributedStringCreate(
        alloc: *const c_void,
        s: *const c_void,
        attrs: *const c_void,
    ) -> *const c_void;
    fn CFRelease(cf: *const c_void);

    fn CTFontCreateWithName(name: *const c_void, size: f64, matrix: *const c_void) -> *const c_void;
    fn CTFontGetAscent(font: *const c_void) -> f64;
    fn CTLineCreateWithAttributedString(s: *const c_void) -> *const c_void;
    fn CTLineDraw(line: *const c_void, ctx: *mut c_void);
    fn CTLineGetTypographicBounds(line: *const c_void, a: *mut f64, d: *mut f64, l: *mut f64)
        -> f64;

    fn CGColorSpaceCreateDeviceRGB() -> *mut c_void;
    fn CGBitmapContextCreate(
        data: *mut c_void,
        w: usize,
        h: usize,
        bpc: usize,
        bpr: usize,
        space: *mut c_void,
        info: u32,
    ) -> *mut c_void;
    fn CGContextSetRGBFillColor(ctx: *mut c_void, r: f64, g: f64, b: f64, a: f64);
    fn CGContextFillRect(ctx: *mut c_void, r: CGRect);
    fn CGContextSetRGBStrokeColor(ctx: *mut c_void, r: f64, g: f64, b: f64, a: f64);
    fn CGContextSetLineWidth(ctx: *mut c_void, w: f64);
    fn CGContextStrokeRect(ctx: *mut c_void, r: CGRect);
    fn CGContextMoveToPoint(ctx: *mut c_void, x: f64, y: f64);
    fn CGContextAddLineToPoint(ctx: *mut c_void, x: f64, y: f64);
    fn CGContextStrokePath(ctx: *mut c_void);
    fn CGContextSetTextPosition(ctx: *mut c_void, x: f64, y: f64);
    fn CGContextAddPath(ctx: *mut c_void, path: *mut c_void);
    fn CGContextFillPath(ctx: *mut c_void);
    fn CGPathCreateWithRoundedRect(rect: CGRect, x: f64, y: f64, t: *const c_void) -> *mut c_void;
    fn CGPathRelease(path: *mut c_void);
    fn CGImageCreate(
        w: usize,
        h: usize,
        bpc: usize,
        bpp: usize,
        bpr: usize,
        space: *mut c_void,
        info: u32,
        provider: *mut c_void,
        decode: *const f64,
        intent: u32,
        props: *const c_void,
    ) -> *mut c_void;
    fn CGDataProviderCreateWithData(
        info: *mut c_void,
        data: *const c_void,
        size: usize,
        release: *const c_void,
    ) -> *mut c_void;
    fn CGBitmapContextCreateImage(ctx: *mut c_void) -> *mut c_void;
    fn CGColorCreateGenericRGB(r: f64, g: f64, b: f64, a: f64) -> *mut c_void;

    static kCTFontAttributeName: *const c_void;
    static kCTForegroundColorAttributeName: *const c_void;
    static kCFTypeDictionaryKeyCallBacks: c_void;
    static kCFTypeDictionaryValueCallBacks: c_void;
    static kCFRunLoopDefaultMode: *const c_void;
}

unsafe fn cls(name: &str) -> Id {
    let c = CString::new(name).unwrap();
    objc_getClass(c.as_ptr())
}

unsafe fn sel(name: &str) -> Sel {
    let c = CString::new(name).unwrap();
    sel_registerName(c.as_ptr())
}

unsafe fn nsstring(s: &str) -> Id {
    let c = CString::new(s).unwrap();
    let alloc: extern "C" fn(Id, Sel) -> Id = std::mem::transmute(objc_msgSend as *const ());
    let init: extern "C" fn(Id, Sel, *const c_char) -> Id = std::mem::transmute(objc_msgSend as *const ());
    let object = alloc(cls("NSString"), sel("alloc"));
    init(object, sel("initWithUTF8String:"), c.as_ptr())
}

macro_rules! m0 {
    ($o:expr, $s:literal) => {{
        let f: unsafe extern "C" fn(Id, Sel) -> Id = std::mem::transmute(objc_msgSend as *const ());
        f($o, sel($s))
    }};
}
macro_rules! boolcall {
    ($o:expr, $s:literal, $a:expr) => {{
        let f: unsafe extern "C" fn(Id, Sel, bool) = std::mem::transmute(objc_msgSend as *const ());
        f($o, sel($s), $a)
    }};
}
macro_rules! voidid {
    ($o:expr, $s:literal, $a:expr) => {{
        let f: unsafe extern "C" fn(Id, Sel, Id) = std::mem::transmute(objc_msgSend as *const ());
        f($o, sel($s), $a)
    }};
}
macro_rules! voidnil {
    ($o:expr, $s:literal) => {{
        let f: unsafe extern "C" fn(Id, Sel, Id) = std::mem::transmute(objc_msgSend as *const ());
        f($o, sel($s), std::ptr::null_mut())
    }};
}
macro_rules! idcall {
    ($o:expr, $s:literal) => {{
        let f: unsafe extern "C" fn(Id, Sel) -> Id = std::mem::transmute(objc_msgSend as *const ());
        f($o, sel($s))
    }};
}
macro_rules! u64call {
    ($o:expr, $s:literal) => {{
        let f: unsafe extern "C" fn(Id, Sel) -> u64 = std::mem::transmute(objc_msgSend as *const ());
        f($o, sel($s))
    }};
}
macro_rules! bool0 {
    ($o:expr, $s:literal) => {{
        let f: unsafe extern "C" fn(Id, Sel) -> bool =
            std::mem::transmute(objc_msgSend as *const ());
        f($o, sel($s))
    }};
}

fn cfstring(s: &str) -> *const c_void {
    unsafe { CFStringCreateWithBytes(std::ptr::null(), s.as_ptr(), s.len() as isize, 0x0800_0100, false) }
}

/// Physical keyboard input forwarded to the browser loop.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Key {
    Char(char),
    Enter,
    Backspace,
    Escape,
    Quit,
    Tab,
    /// Left mouse click, in canvas pixels from the top-left corner.
    Klik(i32, i32),
}

/// A software RGBA canvas. Every pixel is written by this crate.
pub struct Canvas {
    pub w: usize,
    pub h: usize,
    buf: Vec<u8>,
    ctx: *mut c_void,
    space: *mut c_void,
}

impl Canvas {
    pub fn new(w: usize, h: usize) -> Self {
        unsafe {
            let space = CGColorSpaceCreateDeviceRGB();
            let mut buf = vec![0u8; w * h * 4];
            let info = 1u32 | (4u32 << 12);
            let ctx = CGBitmapContextCreate(
                buf.as_mut_ptr() as *mut c_void,
                w,
                h,
                8,
                w * 4,
                space,
                info,
            );
            Canvas { w, h, buf, ctx, space }
        }
    }

    fn y(&self, top: f64, h: f64) -> f64 {
        self.h as f64 - (top + h)
    }

    pub fn fill(&mut self, x: f64, y: f64, w: f64, h: f64, c: (f64, f64, f64)) {
        unsafe {
            CGContextSetRGBFillColor(self.ctx, c.0, c.1, c.2, 1.0);
            CGContextFillRect(self.ctx, CGRect::new(x, self.y(y, h), w, h));
        }
    }

    pub fn stroke(&mut self, x: f64, y: f64, w: f64, h: f64, c: (f64, f64, f64)) {
        unsafe {
            CGContextSetRGBStrokeColor(self.ctx, c.0, c.1, c.2, 1.0);
            CGContextSetLineWidth(self.ctx, 1.0);
            CGContextStrokeRect(self.ctx, CGRect::new(x, self.y(y, h), w, h));
        }
    }

    pub fn line(&mut self, x1: f64, y1: f64, x2: f64, y2: f64, c: (f64, f64, f64)) {
        unsafe {
            CGContextSetRGBStrokeColor(self.ctx, c.0, c.1, c.2, 1.0);
            CGContextSetLineWidth(self.ctx, 1.0);
            CGContextMoveToPoint(self.ctx, x1, self.h as f64 - y1);
            CGContextAddLineToPoint(self.ctx, x2, self.h as f64 - y2);
            CGContextStrokePath(self.ctx);
        }
    }

    pub fn rounded(
        &mut self,
        x: f64,
        y: f64,
        w: f64,
        h: f64,
        r: f64,
        fill: Option<(f64, f64, f64)>,
        stroke: Option<(f64, f64, f64)>,
    ) {
        unsafe {
            let path = CGPathCreateWithRoundedRect(CGRect::new(x, self.y(y, h), w, h), r, r, std::ptr::null());
            if let Some(c) = fill {
                CGContextSetRGBFillColor(self.ctx, c.0, c.1, c.2, 1.0);
                CGContextAddPath(self.ctx, path);
                CGContextFillPath(self.ctx);
            }
            if let Some(c) = stroke {
                CGContextSetRGBStrokeColor(self.ctx, c.0, c.1, c.2, 1.0);
                CGContextSetLineWidth(self.ctx, 1.0);
                CGContextAddPath(self.ctx, path);
                CGContextStrokePath(self.ctx);
            }
            CGPathRelease(path);
        }
    }

    pub fn text(&mut self, x: f64, y: f64, size: f64, c: (f64, f64, f64), s: &str) {
        self.text_font(x, y, size, c, s, "Menlo");
    }

    pub fn text_bold(&mut self, x: f64, y: f64, size: f64, c: (f64, f64, f64), s: &str) {
        self.text_font(x, y, size, c, s, "Menlo-Bold");
    }

    fn text_font(&mut self, x: f64, y: f64, size: f64, c: (f64, f64, f64), s: &str, family: &str) {
        if s.is_empty() {
            return;
        }
        let shaped;
        let s = if starts_rtl(s) {
            shaped = format!("\u{200F}{s}");
            shaped.as_str()
        } else {
            s
        };
        unsafe {
            let font = CTFontCreateWithName(cfstring(family), size, std::ptr::null());
            let color = CGColorCreateGenericRGB(c.0, c.1, c.2, 1.0);
            let keys = [kCTFontAttributeName, kCTForegroundColorAttributeName];
            let vals = [font as *const c_void, color as *const c_void];
            let dict = CFDictionaryCreate(
                std::ptr::null(),
                keys.as_ptr(),
                vals.as_ptr(),
                2,
                &kCFTypeDictionaryKeyCallBacks as *const c_void,
                &kCFTypeDictionaryValueCallBacks as *const c_void,
            );
            let cs = cfstring(s);
            let astr = CFAttributedStringCreate(std::ptr::null(), cs, dict);
            let line = CTLineCreateWithAttributedString(astr);
            let ascent = CTFontGetAscent(font);
            CGContextSetTextPosition(self.ctx, x, self.h as f64 - (y + ascent));
            CTLineDraw(line, self.ctx);
            CFRelease(line);
            CFRelease(astr);
            CFRelease(cs);
            CFRelease(dict);
            CFRelease(color);
            CFRelease(font as *const c_void);
        }
    }

    pub fn text_width(&self, size: f64, s: &str) -> f64 {
        if s.is_empty() {
            return 0.0;
        }
        unsafe {
            let font = CTFontCreateWithName(cfstring("Menlo"), size, std::ptr::null());
            let color = CGColorCreateGenericRGB(1.0, 1.0, 1.0, 1.0);
            let keys = [kCTFontAttributeName, kCTForegroundColorAttributeName];
            let vals = [font as *const c_void, color as *const c_void];
            let dict = CFDictionaryCreate(
                std::ptr::null(),
                keys.as_ptr(),
                vals.as_ptr(),
                2,
                &kCFTypeDictionaryKeyCallBacks as *const c_void,
                &kCFTypeDictionaryValueCallBacks as *const c_void,
            );
            let cs = cfstring(s);
            let astr = CFAttributedStringCreate(std::ptr::null(), cs, dict);
            let line = CTLineCreateWithAttributedString(astr);
            let width = CTLineGetTypographicBounds(line, std::ptr::null_mut(), std::ptr::null_mut(), std::ptr::null_mut());
            CFRelease(line);
            CFRelease(astr);
            CFRelease(cs);
            CFRelease(dict);
            CFRelease(color);
            CFRelease(font as *const c_void);
            width
        }
    }

    /// Draw text clipped to `max_width` by dropping whole characters.
    pub fn text_fit(&mut self, x: f64, y: f64, size: f64, c: (f64, f64, f64), s: &str, max_width: f64) {
        if max_width <= 0.0 {
            return;
        }
        let mut text = s;
        if self.text_width(size, text) > max_width {
            let mut cut = text.len();
            while cut > 0 {
                cut -= 1;
                while !text.is_char_boundary(cut) {
                    cut -= 1;
                }
                if self.text_width(size, &text[..cut]) <= max_width {
                    text = &text[..cut];
                    break;
                }
            }
        }
        self.text(x, y, size, c, text);
    }

    /// Export the frame at an arbitrary output size (nearest-neighbour
    /// resampling). Layout always happens at the logical size, so exporting a
    /// small or large PPM never clips the interface.
    pub fn write_ppm_scaled(&self, path: &str, out_w: usize, out_h: usize) -> std::io::Result<()> {
        let out_w = out_w.max(1);
        let out_h = out_h.max(1);
        let mut out = format!("P6\n{} {}\n255\n", out_w, out_h).into_bytes();
        out.reserve(out_w * out_h * 3);
        for y in 0..out_h {
            let sy = y * self.h / out_h;
            for x in 0..out_w {
                let sx = x * self.w / out_w;
                let index = (sy * self.w + sx) * 4;
                out.push(self.buf[index]);
                out.push(self.buf[index + 1]);
                out.push(self.buf[index + 2]);
            }
        }
        std::fs::write(path, out)
    }

    pub fn write_ppm(&self, path: &str) -> std::io::Result<()> {
        let mut out = format!("P6\n{} {}\n255\n", self.w, self.h).into_bytes();
        out.reserve(self.w * self.h * 3);
        for px in self.buf.chunks(4) {
            out.extend_from_slice(&px[0..3]);
        }
        std::fs::write(path, out)
    }

    fn nsimage(&self) -> Id {
        unsafe {
            // Let CoreGraphics snapshot the same bitmap context we draw into.
            // This keeps the image's pixel format and colour space in one
            // consistent object, including on newer AppKit releases.
            let cg = CGBitmapContextCreateImage(self.ctx);
            let img = m0!(cls("NSImage"), "alloc");
            let f: unsafe extern "C" fn(Id, Sel, *mut c_void, CGSize) -> Id =
                std::mem::transmute(objc_msgSend as *const ());
            let size = CGSize { width: self.w as f64, height: self.h as f64 };
            let image = f(img, sel("initWithCGImage:size:"), cg, size);
            let _ = cg;
            image
        }
    }
}

fn starts_rtl(text: &str) -> bool {
    for ch in text.chars() {
        if ch.is_ascii_alphabetic() {
            return false;
        }
        let code = ch as u32;
        if (0x0590..=0x08FF).contains(&code) || (0xFB1D..=0xFDFF).contains(&code) || (0xFE70..=0xFEFF).contains(&code) {
            return true;
        }
        if ch.is_alphanumeric() {
            return false;
        }
    }
    false
}

fn decode_key(ev: Id) -> Option<Key> {
    unsafe {
        let code = u64call!(ev, "keyCode");
        let flags = u64call!(ev, "modifierFlags");
        let command = flags & (1 << 20) != 0;
        match code {
            36 | 76 => return Some(Key::Enter),
            51 | 117 => return Some(Key::Backspace),
            53 => return Some(Key::Escape),
            48 => return Some(Key::Tab),
            _ => {}
        }
        let ptr = idcall!(ev, "UTF8String");
        if ptr.is_null() {
            return None;
        }
        let text = CStr::from_ptr(ptr as *const c_char).to_string_lossy();
        if command && text.eq_ignore_ascii_case("q") {
            return Some(Key::Quit);
        }
        let mut chars = text.chars();
        match (chars.next(), chars.next()) {
            (Some(ch), None) => Some(Key::Char(ch)),
            _ => None,
        }
    }
}

#[repr(C)]
#[derive(Clone, Copy)]
struct NSPoint {
    x: f64,
    y: f64,
}

/// Decode a left-mouse-down event into canvas pixels. Cocoa's window origin
/// is bottom-left; the canvas is top-left, so the y coordinate is mirrored.
fn decode_click(ev: Id, canvas_h: usize) -> Option<Key> {
    unsafe {
        let location: unsafe extern "C" fn(Id, Sel) -> NSPoint =
            std::mem::transmute(objc_msgSend as *const ());
        let point = location(ev, sel("locationInWindow"));
        let y = canvas_h as f64 - point.y;
        if point.x.is_finite() && y.is_finite() {
            Some(Key::Klik(point.x.round() as i32, y.round() as i32))
        } else {
            None
        }
    }
}

/// Open a self-drawn window and run the browser loop.
pub fn run_window<F>(title: &str, w: usize, h: usize, mut draw: F) -> i32
where
    F: FnMut(&mut Canvas, Option<Key>) -> bool,
{
    let mut canvas = Canvas::new(w, h);
    if !draw(&mut canvas, None) {
        return 0;
    }
    unsafe {
        let app = m0!(cls("NSApplication"), "sharedApplication");
        let policy: unsafe extern "C" fn(Id, Sel, i64) -> bool =
            std::mem::transmute(objc_msgSend as *const ());
        policy(app, sel("setActivationPolicy:"), 0);

        let alloc = m0!(cls("NSWindow"), "alloc");
        let rect = CGRect::new(80.0, 80.0, w as f64, h as f64);
        let init: unsafe extern "C" fn(Id, Sel, CGRect, u64, u64, bool) -> Id =
            std::mem::transmute(objc_msgSend as *const ());
        let win = init(alloc, sel("initWithContentRect:styleMask:backing:defer:"), rect, 7, 2, false);
        voidid!(win, "setTitle:", nsstring(title));

        let iv = m0!(cls("NSImageView"), "alloc");
        let init_frame: unsafe extern "C" fn(Id, Sel, CGRect) -> Id =
            std::mem::transmute(objc_msgSend as *const ());
        let iv = init_frame(iv, sel("initWithFrame:"), rect);
        voidid!(win, "setContentView:", iv);
        voidnil!(win, "makeKeyAndOrderFront:");
        boolcall!(app, "activateIgnoringOtherApps:", true);

        let mut image = canvas.nsimage();
        voidid!(iv, "setImage:", image);

        let mut running = true;
        while running {
            let pool = m0!(cls("NSAutoreleasePool"), "alloc");
            let pool = m0!(pool, "init");
            let event = {
                let g: unsafe extern "C" fn(Id, Sel, u64, Id, Id, bool) -> Id =
                    std::mem::transmute(objc_msgSend as *const ());
                let date = m0!(cls("NSDate"), "distantPast");
                g(
                    app,
                    sel("nextEventMatchingMask:untilDate:inMode:dequeue:"),
                    u64::MAX,
                    date,
                    kCFRunLoopDefaultMode as Id,
                    true,
                )
            };
            if event.is_null() {
                std::thread::sleep(std::time::Duration::from_millis(6));
            } else {
                let ty = u64call!(event, "type");
                if ty == 10 {
                    if let Some(key) = decode_key(event) {
                        let keep = draw(&mut canvas, Some(key));
                        let next = canvas.nsimage();
                        voidid!(iv, "setImage:", next);
                        let rel: unsafe extern "C" fn(Id, Sel) = std::mem::transmute(objc_msgSend as *const ());
                        rel(image, sel("release"));
                        image = next;
                        voidnil!(win, "displayIfNeeded");
                        if !keep {
                            running = false;
                        }
                    }
                } else if ty == 1 {
                    if let Some(key) = decode_click(event, canvas.h) {
                        let keep = draw(&mut canvas, Some(key));
                        let next = canvas.nsimage();
                        voidid!(iv, "setImage:", next);
                        let rel: unsafe extern "C" fn(Id, Sel) = std::mem::transmute(objc_msgSend as *const ());
                        rel(image, sel("release"));
                        image = next;
                        voidnil!(win, "displayIfNeeded");
                        if !keep {
                            running = false;
                        }
                    }
                } else {
                    voidid!(app, "sendEvent:", event);
                }
                let visible = bool0!(win, "isVisible");
                if !visible {
                    running = false;
                }
            }
            let drain: unsafe extern "C" fn(Id, Sel) = std::mem::transmute(objc_msgSend as *const ());
            drain(pool, sel("drain"));
        }
        let rel: unsafe extern "C" fn(Id, Sel) = std::mem::transmute(objc_msgSend as *const ());
        rel(image, sel("release"));
    }
    0
}
