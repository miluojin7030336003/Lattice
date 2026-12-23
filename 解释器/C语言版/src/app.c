/*
 * Lattice C.app — a double-clickable native window, written entirely in C.
 *
 * AppKit is not used through Objective-C source files.  This C program calls
 * the Objective-C runtime directly (objc_msgSend/class_addMethod) and links
 * only against the system AppKit framework.  The editor, buttons, output view,
 * delegate and menu are all constructed by the C functions below.  The
 * interpreter comes from lattice.c, the same pure-C core as `lattice-c`.
 */

#include "lattice.h"

#include <float.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void *ObjcId;
typedef void *ObjcSEL;
typedef signed char ObjcBOOL;
typedef unsigned long ObjcNSUInteger;
typedef long ObjcNSInteger;

typedef struct { double x; double y; } ObjcPoint;
typedef struct { double width; double height; } ObjcSize;
typedef struct { ObjcPoint origin; ObjcSize size; } ObjcRect;
typedef struct { ObjcNSUInteger location; ObjcNSUInteger length; } ObjcRange;

static ObjcSEL os(const char *name)
{
    return sel_registerName(name);
}

static ObjcId oclass(const char *name)
{
    return (ObjcId)objc_getClass(name);
}

/* Typed objc_msgSend helpers.  The exact prototype matters for structs on
   arm64, hence the small collection instead of an untyped variadic call. */
static ObjcId m0(ObjcId o, const char *s)
{
    return ((ObjcId (*)(ObjcId, ObjcSEL))objc_msgSend)(o, os(s));
}

static ObjcId m1(ObjcId o, const char *s, ObjcId a)
{
    return ((ObjcId (*)(ObjcId, ObjcSEL, ObjcId))objc_msgSend)(o, os(s), a);
}

static void v0(ObjcId o, const char *s)
{
    ((void (*)(ObjcId, ObjcSEL))objc_msgSend)(o, os(s));
}

static void v1(ObjcId o, const char *s, ObjcId a)
{
    ((void (*)(ObjcId, ObjcSEL, ObjcId))objc_msgSend)(o, os(s), a);
}

static void vbool(ObjcId o, const char *s, ObjcBOOL a)
{
    ((void (*)(ObjcId, ObjcSEL, ObjcBOOL))objc_msgSend)(o, os(s), a);
}

static void vuint(ObjcId o, const char *s, ObjcNSUInteger a)
{
    ((void (*)(ObjcId, ObjcSEL, ObjcNSUInteger))objc_msgSend)(o, os(s), a);
}

static void vrect(ObjcId o, const char *s, ObjcRect r)
{
    ((void (*)(ObjcId, ObjcSEL, ObjcRect))objc_msgSend)(o, os(s), r);
}

static void vsize(ObjcId o, const char *s, ObjcSize z)
{
    ((void (*)(ObjcId, ObjcSEL, ObjcSize))objc_msgSend)(o, os(s), z);
}

static void vsel(ObjcId o, const char *s, ObjcSEL a)
{
    ((void (*)(ObjcId, ObjcSEL, ObjcSEL))objc_msgSend)(o, os(s), a);
}

static ObjcId m1rect(ObjcId o, const char *s, ObjcRect r)
{
    return ((ObjcId (*)(ObjcId, ObjcSEL, ObjcRect))objc_msgSend)(o, os(s), r);
}

static ObjcRect mrect0(ObjcId o, const char *s)
{
    return ((ObjcRect (*)(ObjcId, ObjcSEL))objc_msgSend)(o, os(s));
}

static const char *mcstr0(ObjcId o, const char *s)
{
    return ((const char *(*)(ObjcId, ObjcSEL))objc_msgSend)(o, os(s));
}

static ObjcNSUInteger muint0(ObjcId o, const char *s)
{
    return ((ObjcNSUInteger (*)(ObjcId, ObjcSEL))objc_msgSend)(o, os(s));
}

static ObjcBOOL mbool1(ObjcId o, const char *s, ObjcId a)
{
    return ((ObjcBOOL (*)(ObjcId, ObjcSEL, ObjcId))objc_msgSend)(o, os(s), a);
}

static ObjcId class_objsize1(const char *cls, const char *s, double z)
{
    return ((ObjcId (*)(ObjcId, ObjcSEL, double))objc_msgSend)(oclass(cls), os(s), z);
}

static ObjcId class_obj1(ObjcId cls, const char *s, ObjcId a)
{
    return ((ObjcId (*)(ObjcId, ObjcSEL, ObjcId))objc_msgSend)(cls, os(s), a);
}

static ObjcRect rect_make(double x, double y, double w, double h)
{
    ObjcRect r = {{x, y}, {w, h}};
    return r;
}

static ObjcSize size_make(double w, double h)
{
    ObjcSize z = {w, h};
    return z;
}

static ObjcRect rect_at_top(double content_height, double x, double top,
                            double w, double h)
{
    return rect_make(x, content_height - top - h, w, h);
}

static ObjcId nsstr(const char *utf8)
{
    return class_obj1(oclass("NSString"), "stringWithUTF8String:",
                      (ObjcId)utf8);
}

/* Global UI objects.  The process keeps them for its lifetime, just like
   top-level widgets in a normal Cocoa application. */
static ObjcId g_app;
static ObjcId g_delegate;
static ObjcId g_window;
static ObjcId g_source_view;
static ObjcId g_output_view;
static ObjcId g_status_label;
static ObjcId g_run_button;
static ObjcId g_next_button;
static ObjcId g_clear_button;
static ObjcId g_help_button;
static int g_example_index = 2;
static int g_smoke = 0;
static const char *g_drive_png = NULL;

static ObjcId make_label(ObjcRect frame, const char *text, double font_size,
                         int bold)
{
    ObjcId label = class_obj1(oclass("NSTextField"), "labelWithString:",
                              nsstr(text));
    vrect(label, "setFrame:", frame);
    ObjcId font = class_objsize1("NSFont", bold ? "boldSystemFontOfSize:"
                                               : "systemFontOfSize:",
                                 font_size);
    v1(label, "setFont:", font);
    return label;
}

static ObjcId make_button(ObjcRect frame, const char *title, const char *action)
{
    ObjcId btn = m0(m0(oclass("NSButton"), "alloc"), "init");
    vrect(btn, "setFrame:", frame);
    v1(btn, "setTitle:", nsstr(title));
    v1(btn, "setTarget:", g_delegate);
    vsel(btn, "setAction:", os(action));
    vuint(btn, "setBezelStyle:", 1); /* NSBezelStylePush (rounded push button) */
    return btn;
}

/*
 * A scroll view whose document view is an NSTextView.  The returned object is
 * the scroll view; *out_text receives the text view used for setString:.
 */
static ObjcId make_scroll_text(ObjcRect frame, int editable, ObjcId *out_text)
{
    ObjcId scroll = m0(oclass("NSScrollView"), "alloc");
    scroll = m1rect(scroll, "initWithFrame:", frame);
    vbool(scroll, "setHasVerticalScroller:", 1);
    vbool(scroll, "setAutohidesScrollers:", 1);
    vuint(scroll, "setBorderType:", 2);
    vbool(scroll, "setDrawsBackground:", 1);

    ObjcRect text_frame = rect_make(0, 0, frame.size.width, frame.size.height);
    ObjcId text = m0(oclass("NSTextView"), "alloc");
    text = m1rect(text, "initWithFrame:", text_frame);
    vbool(text, "setEditable:", editable ? 1 : 0);
    vbool(text, "setSelectable:", 1);
    vbool(text, "setRichText:", 0);
    vbool(text, "setVerticallyResizable:", 1);
    vbool(text, "setHorizontallyResizable:", 0);
    vuint(text, "setAutoresizingMask:", 2); /* NSViewWidthSizable */
    vbool(text, "setDrawsBackground:", 1);
    vbool(text, "setAllowsUndo:", editable ? 1 : 0);
    ObjcId mono = class_objsize1("NSFont", "userFixedPitchFontOfSize:", 13.0);
    v1(text, "setFont:", mono);
    v1(text, "setTextColor:", m0(oclass("NSColor"), "textColor"));
    v1(text, "setBackgroundColor:", m0(oclass("NSColor"), "textBackgroundColor"));
    v1(text, "setInsertionPointColor:", m0(oclass("NSColor"), "textColor"));
    vsize(text, "setTextContainerInset:", size_make(8, 8));
    vsize(text, "setMinSize:", size_make(0, 0));
    vsize(text, "setMaxSize:", size_make(FLT_MAX, FLT_MAX));
    ObjcId container = m0(text, "textContainer");
    if (container) {
        vbool(container, "setWidthTracksTextView:", 1);
        vbool(container, "setHeightTracksTextView:", 0);
        vsize(container, "setContainerSize:", size_make(FLT_MAX, FLT_MAX));
    }
    /* Code editors should not silently change quotes, dashes or spelling. */
    vbool(text, "setAutomaticQuoteSubstitutionEnabled:", 0);
    vbool(text, "setAutomaticDashSubstitutionEnabled:", 0);
    vbool(text, "setAutomaticTextReplacementEnabled:", 0);
    vbool(text, "setAutomaticSpellingCorrectionEnabled:", 0);
    vbool(text, "setContinuousSpellCheckingEnabled:", 0);
    vbool(text, "setGrammarCheckingEnabled:", 0);

    v1(scroll, "setDocumentView:", text);
    *out_text = text;
    return scroll;
}

static void set_text_view(ObjcId view, const char *text)
{
    v1(view, "setString:", nsstr(text ? text : ""));
    v1(view, "scrollToBeginningOfDocument:", NULL);
}

static char *copy_nsstring_utf8(ObjcId s)
{
    const char *utf8 = s ? mcstr0(s, "UTF8String") : NULL;
    if (!utf8)
        utf8 = "";
    size_t n = strlen(utf8);
    char *copy = malloc(n + 1);
    if (!copy) {
        fputs("Lattice-fout: geheugen tekort\n", stderr);
        exit(2);
    }
    memcpy(copy, utf8, n + 1);
    return copy;
}

static char *copy_text_view_utf8(ObjcId view)
{
    return copy_nsstring_utf8(m0(view, "string"));
}

static char *copy_label_utf8(ObjcId label)
{
    return copy_nsstring_utf8(m0(label, "stringValue"));
}

/*
 * Exercise the NSTextInputClient insertion route that AppKit uses for typed
 * text.  This is still an in-process test (not a synthetic OS keyboard event),
 * but it changes the real NSTextView through its input-system method rather
 * than replacing its storage behind its back.
 */
static int insert_text_via_input(ObjcId view, const char *text)
{
    ObjcId old = m0(view, "string");
    ObjcNSUInteger len = old ? muint0(old, "length") : 0;
    ObjcRange range = {0, len};
    ((void (*)(ObjcId, ObjcSEL, ObjcId, ObjcRange))objc_msgSend)(
        view, os("insertText:replacementRange:"), nsstr(text), range);
    char *after = copy_text_view_utf8(view);
    int same = strcmp(after, text) == 0;
    free(after);
    return same;
}

static int view_text_color_is(ObjcId view, const char *color_method)
{
    ObjcId current = m0(view, "textColor");
    ObjcId wanted = m0(oclass("NSColor"), color_method);
    return current && wanted && mbool1(current, "isEqual:", wanted);
}

/* Capture the actual AppKit view tree to PNG, with no screen-recording API. */
static int write_view_png(ObjcId view, const char *path)
{
    ObjcRect bounds = mrect0(view, "bounds");
    ObjcId rep = ((ObjcId (*)(ObjcId, ObjcSEL, ObjcRect))objc_msgSend)(
        view, os("bitmapImageRepForCachingDisplayInRect:"), bounds);
    if (!rep)
        return 0;
    ((void (*)(ObjcId, ObjcSEL, ObjcRect, ObjcId))objc_msgSend)(
        view, os("cacheDisplayInRect:toBitmapImageRep:"), bounds, rep);
    ObjcId properties = m0(oclass("NSDictionary"), "dictionary");
    ObjcId png = ((ObjcId (*)(ObjcId, ObjcSEL, ObjcNSUInteger, ObjcId))objc_msgSend)(
        rep, os("representationUsingType:properties:"),
        4 /* NSBitmapImageFileTypePNG */, properties);
    if (!png)
        return 0;
    ObjcBOOL ok = ((ObjcBOOL (*)(ObjcId, ObjcSEL, ObjcId, ObjcBOOL))objc_msgSend)(
        png, os("writeToFile:atomically:"), nsstr(path), 1);
    return ok != 0;
}

static void set_status(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (g_status_label)
        v1(g_status_label, "setStringValue:", nsstr(buf));
}

static void load_example(int index)
{
    int count = lattice_example_count();
    if (count <= 0)
        return;
    g_example_index = ((index % count) + count) % count;
    set_text_view(g_source_view,
                  lattice_example_source(g_example_index));
    set_text_view(g_output_view, "");
    v1(g_output_view, "setTextColor:", m0(oclass("NSColor"), "textColor"));
    set_status("已载入内置示例 %d/%d：%s。修改代码后点击“运行”。",
               g_example_index + 1, count,
               lattice_example_name(g_example_index));
}

static void do_run(void)
{
    char *source = copy_text_view_utf8(g_source_view);
    LatticeResult result;
    lattice_run_source(source, &result);
    free(source);

    if (result.ok) {
        set_text_view(g_output_view,
                      result.output ? result.output : "");
        v1(g_output_view, "setTextColor:", m0(oclass("NSColor"), "textColor"));
        set_status("完成 · %lld 个解 · %llu 次求解赋值",
                   result.solutions, result.assignments);
    } else {
        size_t n = result.output_len + strlen(result.error) + 2;
        char *combined = malloc(n + 1);
        if (!combined) {
            lattice_result_free(&result);
            return;
        }
        size_t pos = 0;
        if (result.output_len) {
            memcpy(combined, result.output, result.output_len);
            pos = result.output_len;
            if (pos && combined[pos - 1] != '\n')
                combined[pos++] = '\n';
        }
        strcpy(combined + pos, result.error);
        set_text_view(g_output_view, combined);
        v1(g_output_view, "setTextColor:", m0(oclass("NSColor"), "redColor"));
        set_status("错误 · 第 %d 行 · 详情见输出", result.line);
        free(combined);
    }
    lattice_result_free(&result);
}

static void show_help(void)
{
    set_text_view(g_output_view, lattice_syntax_help());
    v1(g_output_view, "setTextColor:", m0(oclass("NSColor"), "textColor"));
    set_status("已显示内置语法速查；完整规则见 文档/Lattice语法规则.md。");
}

static void clear_output(void)
{
    set_text_view(g_output_view, "");
    set_status("输出已清空；源码保持不变。");
}

/* Delegate callbacks.  Cocoa calls these through the method table added to
   our dynamically created NSObject subclass. */
static void on_run(ObjcId self, ObjcSEL cmd, ObjcId sender)
{
    (void)self; (void)cmd; (void)sender;
    do_run();
}

static void on_next_example(ObjcId self, ObjcSEL cmd, ObjcId sender)
{
    (void)self; (void)cmd; (void)sender;
    load_example(g_example_index + 1);
}

static void on_clear(ObjcId self, ObjcSEL cmd, ObjcId sender)
{
    (void)self; (void)cmd; (void)sender;
    clear_output();
}

static void on_help(ObjcId self, ObjcSEL cmd, ObjcId sender)
{
    (void)self; (void)cmd; (void)sender;
    show_help();
}

static ObjcBOOL on_should_terminate(ObjcId self, ObjcSEL cmd, ObjcId sender)
{
    (void)self; (void)cmd; (void)sender;
    return 1;
}

/* Menu items are created directly through the Objective-C runtime too. */
static ObjcId menu_item(ObjcId menu, const char *title, const char *action,
                        const char *key)
{
    ObjcId item = m0(oclass("NSMenuItem"), "alloc");
    item = ((ObjcId (*)(ObjcId, ObjcSEL, ObjcId, ObjcSEL, ObjcId))objc_msgSend)(
        item, os("initWithTitle:action:keyEquivalent:"), nsstr(title),
        action ? os(action) : NULL, nsstr(key ? key : ""));
    v1(menu, "addItem:", item);
    return item;
}

static void make_menus(void)
{
    ObjcId main_menu = m0(oclass("NSMenu"), "alloc");
    main_menu = m1(main_menu, "initWithTitle:", nsstr("Lattice C"));

    ObjcId app_item = menu_item(main_menu, "Lattice C", NULL, "");
    ObjcId app_menu = m0(oclass("NSMenu"), "alloc");
    app_menu = m1(app_menu, "initWithTitle:", nsstr("Lattice C"));
    menu_item(app_menu, "About Lattice C", NULL, "");
    menu_item(app_menu, "Hide Lattice C", "hide:", "h");
    menu_item(app_menu, "Hide Others", "hideOtherApplications:", "h");
    menu_item(app_menu, "Quit Lattice C", "terminate:", "q");
    v1(app_item, "setSubmenu:", app_menu);

    ObjcId edit_item = menu_item(main_menu, "Edit", NULL, "");
    ObjcId edit_menu = m0(oclass("NSMenu"), "alloc");
    edit_menu = m1(edit_menu, "initWithTitle:", nsstr("Edit"));
    menu_item(edit_menu, "Undo", "undo:", "z");
    menu_item(edit_menu, "Redo", "redo:", "Z");
    menu_item(edit_menu, "Cut", "cut:", "x");
    menu_item(edit_menu, "Copy", "copy:", "c");
    menu_item(edit_menu, "Paste", "paste:", "v");
    menu_item(edit_menu, "Select All", "selectAll:", "a");
    v1(edit_item, "setSubmenu:", edit_menu);

    v1(g_app, "setMainMenu:", main_menu);
}

static void build_interface(void)
{
    make_menus();

    ObjcId win_alloc = m0(oclass("NSWindow"), "alloc");
    g_window = ((ObjcId (*)(ObjcId, ObjcSEL, ObjcRect, ObjcNSUInteger,
                            ObjcNSUInteger, ObjcBOOL))objc_msgSend)(
        win_alloc, os("initWithContentRect:styleMask:backing:defer:"),
        rect_make(0, 0, 1000, 700), 7 /* titled | closable | miniaturizable */,
        2 /* NSBackingStoreBuffered */, 0);
    v1(g_window, "setTitle:", nsstr("Lattice C — 纯 C 解释器"));
    v0(g_window, "center");

    ObjcId content = m0(g_window, "contentView");
    ObjcRect bounds = mrect0(content, "frame");
    double H = bounds.size.height;
    /* Keep the surface opaque in light and dark system appearance; this also
       lets the in-process PNG capture include the real window backdrop. */
    vbool(content, "setWantsLayer:", 1);
    ObjcId content_layer = m0(content, "layer");
    if (content_layer) {
        ObjcId backdrop = m0(oclass("NSColor"), "windowBackgroundColor");
        ObjcId cg_color = backdrop ? m0(backdrop, "CGColor") : NULL;
        if (cg_color)
            v1(content_layer, "setBackgroundColor:", cg_color);
    }

    v1(content, "addSubview:",
       make_label(rect_at_top(H, 20, 14, 700, 30),
                  "Lattice C — 指令式语言 + 有限域约束求解", 23, 1));
    v1(content, "addSubview:",
       make_label(rect_at_top(H, 20, 46, 940, 20),
                  "纯 C 解释器 · 内嵌五个示例 · 不用宿主文件、宿主脚本或 WebView · 点击“运行”或“语法说明”",
                  12, 0));

    v1(content, "addSubview:",
       make_label(rect_at_top(H, 20, 72, 800, 18),
                  "源代码（可直接编辑；关键字与错误消息为荷兰语）", 13, 1));

    ObjcId source_scroll =
        make_scroll_text(rect_at_top(H, 20, 94, 960, 370), 1, &g_source_view);
    v1(content, "addSubview:", source_scroll);

    double button_top = 474;
    g_run_button = make_button(rect_at_top(H, 20, button_top, 140, 32),
                               "▶ 运行", "runClicked:");
    v1(content, "addSubview:", g_run_button);
    g_next_button = make_button(rect_at_top(H, 168, button_top, 132, 32),
                                "下一示例 →", "nextExampleClicked:");
    v1(content, "addSubview:", g_next_button);
    g_clear_button = make_button(rect_at_top(H, 308, button_top, 132, 32),
                                 "清空输出", "clearClicked:");
    v1(content, "addSubview:", g_clear_button);
    g_help_button = make_button(rect_at_top(H, 448, button_top, 132, 32),
                                "语法说明", "helpClicked:");
    v1(content, "addSubview:", g_help_button);

    g_status_label =
        make_label(rect_at_top(H, 20, 514, 960, 22), "就绪", 12, 0);
    v1(content, "addSubview:", g_status_label);

    v1(content, "addSubview:",
       make_label(rect_at_top(H, 20, 542, 800, 18),
                  "输出与错误", 13, 1));
    ObjcId output_scroll =
        make_scroll_text(rect_at_top(H, 20, 564, 960, 118), 0, &g_output_view);
    v1(content, "addSubview:", output_scroll);

    load_example(g_example_index);
    /* The smoke run exercises controls without taking over the desktop. */
    if (!g_smoke && !getenv("LATTICE_C_SMOKE")) {
        v1(g_window, "makeKeyAndOrderFront:", NULL);
        vbool(g_app, "activateIgnoringOtherApps:", 1);
    }
}

/*
 * Optional build verification: LATTICE_C_SMOKE=1 performs the same target/
 * action paths as the Run, Next example and Help buttons and checks the
 * resulting native text views.  Normal double-click launches never set it.
 */
static void smoke_test_and_exit(void)
{
    char *src = copy_text_view_utf8(g_source_view);
    int has_default = strstr(src, "pseudo-sudoku") != NULL;
    free(src);
    v1(g_run_button, "performClick:", NULL);
    char *out = copy_text_view_utf8(g_output_view);
    int worked = strstr(out, "1 2 3 4") != NULL;
    free(out);
    v1(g_next_button, "performClick:", NULL);
    src = copy_text_view_utf8(g_source_view);
    int next_example = g_example_index == 3 &&
                       strstr(src, "Geordende drietallen") != NULL;
    free(src);
    v1(g_help_button, "performClick:", NULL);
    out = copy_text_view_utf8(g_output_view);
    int helped = strstr(out, "SYNTAX REFERENCE") != NULL;
    free(out);
    v1(g_clear_button, "performClick:", NULL);
    out = copy_text_view_utf8(g_output_view);
    int cleared = out[0] == '\0';
    free(out);
    printf("Lattice C smoke: default=%s run=%s next=%s help=%s clear=%s\n",
           has_default ? "ok" : "fail", worked ? "ok" : "fail",
           next_example ? "ok" : "fail", helped ? "ok" : "fail",
           cleared ? "ok" : "fail");
    fflush(stdout);
    exit(has_default && worked && next_example && helped && cleared ? 0 : 1);
}

/*
 * Deferred native-editor test.  It rewrites the real source NSTextView through
 * NSTextInputClient's insertText:replacementRange:, clicks the real Run button
 * twice, checks the visible status/output text and their NSColor, and can
 * export the actual view tree as PNG.  The short delay is scheduled on the
 * delegate so this runs inside NSApplication's event loop, not before drawing.
 */
static void drive_test_and_exit(void)
{
    char *initial = copy_text_view_utf8(g_source_view);
    int initial_ok = strstr(initial, "pseudo-sudoku") != NULL;
    free(initial);

    const char *good_source =
        "domein keuze = 1..3\n"
        "variabele a in keuze\n"
        "beperking a > 1\n"
        "oplossen { toon \"a=\" + tekst(a) }\n";
    v1(g_window, "makeFirstResponder:", g_source_view);
    int input_ok = insert_text_via_input(g_source_view, good_source);
    v1(g_run_button, "performClick:", NULL);
    char *out = copy_text_view_utf8(g_output_view);
    char *status = copy_label_utf8(g_status_label);
    int run_ok = strcmp(out, "a=2\na=3\n") == 0;
    int status_ok = strstr(status, "完成") && strstr(status, "2 个解") &&
                    strstr(status, "3 次求解赋值");
    int text_color_ok = view_text_color_is(g_output_view, "textColor");
    free(out);
    free(status);

    int snapshot_ok = 1;
    if (g_drive_png) {
        ObjcId content = m0(g_window, "contentView");
        ObjcId frame_view = m0(content, "superview");
        if (!frame_view)
            frame_view = content;
        /* No blinking insertion caret in the evidence capture. */
        v1(g_window, "makeFirstResponder:", NULL);
        v0(content, "layoutSubtreeIfNeeded");
        v0(content, "display");
        v0(frame_view, "displayIfNeeded");
        snapshot_ok = write_view_png(frame_view, g_drive_png);
    }

    const char *bad_source = "toon onbekend\n";
    v1(g_window, "makeFirstResponder:", g_source_view);
    int bad_input_ok = insert_text_via_input(g_source_view, bad_source);
    v1(g_run_button, "performClick:", NULL);
    out = copy_text_view_utf8(g_output_view);
    status = copy_label_utf8(g_status_label);
    int error_output_ok =
        strstr(out, "Lattice-fout [regel 1]: onbekende variabele 'onbekend'") != NULL;
    int error_status_ok = strstr(status, "错误") && strstr(status, "第 1 行");
    int red_ok = view_text_color_is(g_output_view, "redColor");
    free(out);
    free(status);

    int ok = initial_ok && input_ok && run_ok && status_ok && text_color_ok &&
             snapshot_ok && bad_input_ok && error_output_ok && error_status_ok &&
             red_ok;
    printf("Lattice C drive: initial=%s input=%s run=%s status=%s color=%s "
           "snapshot=%s bad-input=%s error-output=%s error-status=%s red=%s\n",
           initial_ok ? "ok" : "fail", input_ok ? "ok" : "fail",
           run_ok ? "ok" : "fail", status_ok ? "ok" : "fail",
           text_color_ok ? "ok" : "fail", snapshot_ok ? "ok" : "fail",
           bad_input_ok ? "ok" : "fail",
           error_output_ok ? "ok" : "fail", error_status_ok ? "ok" : "fail",
           red_ok ? "ok" : "fail");
    fflush(stdout);
    exit(ok ? 0 : 1);
}

static void on_drive(ObjcId self, ObjcSEL cmd, ObjcId sender)
{
    (void)self;
    (void)cmd;
    (void)sender;
    drive_test_and_exit();
}

static void on_did_launch(ObjcId self, ObjcSEL cmd, ObjcId notification)
{
    (void)self;
    (void)cmd;
    (void)notification;
    build_interface();
    if (g_drive_png) {
        ((void (*)(ObjcId, ObjcSEL, ObjcSEL, ObjcId, double))objc_msgSend)(
            g_delegate, os("performSelector:withObject:afterDelay:"),
            os("driveTest:"), NULL, 0.3);
        return;
    }
    if (g_smoke || getenv("LATTICE_C_SMOKE"))
        smoke_test_and_exit();
}

static void register_delegate(void)
{
    Class cls = objc_allocateClassPair((Class)oclass("NSObject"),
                                       "LatticeCDelegate", 0);
    if (!cls) {
        fputs("Lattice-fout: kan de Cocoa-delegatieklasse niet maken\n", stderr);
        exit(2);
    }
    class_addMethod(cls, os("runClicked:"), (IMP)on_run, "v@:@");
    class_addMethod(cls, os("nextExampleClicked:"), (IMP)on_next_example, "v@:@");
    class_addMethod(cls, os("clearClicked:"), (IMP)on_clear, "v@:@");
    class_addMethod(cls, os("helpClicked:"), (IMP)on_help, "v@:@");
    class_addMethod(cls, os("driveTest:"), (IMP)on_drive, "v@:@");
    class_addMethod(cls, os("applicationShouldTerminateAfterLastWindowClosed:"),
                    (IMP)on_should_terminate, "c@:@");
    class_addMethod(cls, os("applicationDidFinishLaunching:"),
                    (IMP)on_did_launch, "v@:@");
    objc_registerClassPair(cls);
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++)
        if (strcmp(argv[i], "--smoke") == 0)
            g_smoke = 1;
        else if (strcmp(argv[i], "--drive") == 0 && i + 1 < argc)
            g_drive_png = argv[++i];
    register_delegate();
    g_app = m0(oclass("NSApplication"), "sharedApplication");
    /* NSApplicationActivationPolicyRegular */
    ((void (*)(ObjcId, ObjcSEL, ObjcNSInteger))objc_msgSend)(
        g_app, os("setActivationPolicy:"), 0);
    /* Delegate is set in build_interface, which applicationDidFinishLaunching:
       calls with the notification as its third argument.  We first create an
       instance and install it here so run's finishLaunching finds it. */
    Class cls = objc_lookUpClass("LatticeCDelegate");
    ObjcId delegate = m0(m0((ObjcId)cls, "alloc"), "init");
    g_delegate = delegate;
    v1(g_app, "setDelegate:", delegate);
    v0(g_app, "finishLaunching");
    v0(g_app, "run");
    return 0;
}
