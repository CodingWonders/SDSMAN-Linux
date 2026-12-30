#include "picture.h"
#include "iris.h"
#include <X11/Xft/Xft.h>
#include <Xm/XmAll.h>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <png.h>
#include <unistd.h>

static Bitmap readPng(const std::string &data) {
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_memory(&image, data.data(), data.size())) throw std::runtime_error(image.message);
    if (uint64_t(image.width) * image.height > 64000000) { png_image_free(&image); throw std::runtime_error("PNG"); }
    image.format = PNG_FORMAT_RGB;
    Bitmap p;
    p.width = int(image.width);
    p.height = int(image.height);
    p.rgb.resize(PNG_IMAGE_SIZE(image));
    png_color white{255, 255, 255};
    if (!png_image_finish_read(&image, &white, p.rgb.data(), 0, nullptr)) throw std::runtime_error(image.message);
    return p;
}
Bitmap Bitmap::read(const std::string &file) {
    std::string data = readFile(file);
    if (data.starts_with("\x89PNG")) return readPng(data);
    std::string tool = findProgram("magick");
    if (tool.empty()) tool = findProgram("convert");
    if (tool.empty()) throw std::runtime_error(tr("Motif", "PictureNeedsPng"));
    // Only for the kinds of picture that need no other file.
    const char *kind = data.starts_with("\xFF\xD8") ? "jpeg:" : data.starts_with("GIF8") ? "gif:" : data.starts_with("BM") ? "bmp:" : nullptr;
    if (!kind) throw std::runtime_error(tr("Motif", "PictureNeedsPng"));
    std::string out = xdgDir("XDG_CACHE_HOME", ".cache") + "/picture-" + std::to_string(getpid()) + ".png";
    auto r = runProgram({tool, kind + std::filesystem::absolute(file).string() + "[0]", "-auto-orient", "-resize", "1600x1600>", "png:" + out});
    std::string png;
    if (r.status == 0) png = readFile(out);
    unlink(out.c_str());
    if (png.empty()) throw std::runtime_error(trim(r.output));
    return readPng(png);
}
Bitmap Bitmap::crop(double x, double y, double side, int size) const {
    Bitmap p;
    p.width = p.height = size;
    p.rgb.resize(size_t(size) * size_t(size) * 3);
    double step = side / size;
    for (int j = 0; j < size; ++j)
        for (int i = 0; i < size; ++i) {
            int x0 = std::clamp(int(x + i * step), 0, width - 1), x1 = std::clamp(int(x + (i + 1) * step), x0 + 1, std::max(x0 + 1, width));
            int y0 = std::clamp(int(y + j * step), 0, height - 1), y1 = std::clamp(int(y + (j + 1) * step), y0 + 1, std::max(y0 + 1, height));
            unsigned long sum[3] = {0, 0, 0}, n = 0;
            for (int b = y0; b < y1; ++b) for (int a = x0; a < x1; ++a, ++n) for (size_t c = 0; c < 3; ++c) sum[c] += rgb[(size_t(b) * size_t(width) + size_t(a)) * 3 + c];
            for (size_t c = 0; c < 3; ++c) p.rgb[(size_t(j) * size_t(size) + size_t(i)) * 3 + c] = (unsigned char)(sum[c] / n);
        }
    return p;
}
Pixmap makePixmap(const Bitmap &p) {
    Display *d = XtDisplay(ui::top);
    int screen = DefaultScreen(d);
    Visual *v = DefaultVisual(d, screen);
    unsigned depth = unsigned(DefaultDepth(d, screen));
    if (v->c_class != TrueColor || p.rgb.empty()) return None;
    XImage *image = XCreateImage(d, v, depth, ZPixmap, 0, nullptr, unsigned(p.width), unsigned(p.height), 32, 0);
    if (!image) return None;
    image->data = static_cast<char *>(calloc(size_t(image->bytes_per_line), size_t(p.height)));
    auto part = [](unsigned long mask, unsigned value) { // puts 8 bits where the mask is
        int shift = __builtin_ctzl(mask), bits = __builtin_popcountl(mask);
        return ((bits >= 8 ? (unsigned long)value << (bits - 8) : value >> (8 - bits)) << shift) & mask;
    };
    for (int y = 0; y < p.height; ++y)
        for (int x = 0; x < p.width; ++x) {
            const unsigned char *c = &p.rgb[(size_t(y) * size_t(p.width) + size_t(x)) * 3];
            XPutPixel(image, x, y, part(v->red_mask, c[0]) | part(v->green_mask, c[1]) | part(v->blue_mask, c[2]));
        }
    Pixmap m = XCreatePixmap(d, DefaultRootWindow(d), unsigned(p.width), unsigned(p.height), depth);
    GC gc = XCreateGC(d, m, 0, nullptr);
    XPutImage(d, m, gc, image, 0, 0, 0, 0, unsigned(p.width), unsigned(p.height));
    XFreeGC(d, gc);
    XDestroyImage(image);
    return m;
}
Pixmap initialsPixmap(const std::string &account, int size) {
    Display *d = XtDisplay(ui::top);
    int screen = DefaultScreen(d);
    Pixmap m = XCreatePixmap(d, DefaultRootWindow(d), unsigned(size), unsigned(size), unsigned(DefaultDepth(d, screen)));
    GC gc = XCreateGC(d, m, 0, nullptr);
    XSetForeground(d, gc, ui::palette().selection);
    XFillRectangle(d, m, gc, 0, 0, unsigned(size), unsigned(size));
    XFreeGC(d, gc);
    std::string name = account.substr(account.find('\\') == std::string::npos ? 0 : account.find('\\') + 1), letter;
    if (!name.empty()) { size_t n = 1; while (n < name.size() && (name[n] & 0xC0) == 0x80) ++n; letter = name.substr(0, n); }
    if (letter.size() == 1) letter[0] = char(toupper(static_cast<unsigned char>(letter[0])));
    XftFont *font = XftFontOpenName(d, screen, (ui::fontFamily() + ":bold:pixelsize=" + std::to_string(size * 6 / 10)).c_str());
    XftDraw *draw = XftDrawCreate(d, m, DefaultVisual(d, screen), DefaultColormap(d, screen));
    XftColor white{WhitePixel(d, screen), {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF}};
    auto text = reinterpret_cast<const FcChar8 *>(letter.data());
    XGlyphInfo g;
    XftTextExtentsUtf8(d, font, text, int(letter.size()), &g);
    XftDrawStringUtf8(draw, &white, font, (size - g.width) / 2 + g.x, (size - g.height) / 2 + g.y, text, int(letter.size()));
    XftDrawDestroy(draw);
    XftFontClose(d, font);
    return m;
}

static std::string pictureFile(const std::string &account) {
    std::string folder = xdgDir("XDG_DATA_HOME", ".local/share") + "/pictures";
    std::filesystem::create_directories(folder);
    return folder + "/" + sha256Hex(lower(account)) + ".png";
}
Bitmap accountPicture(const std::string &account) {
    std::error_code ec;
    std::string file = pictureFile(account);
    if (!std::filesystem::exists(file, ec)) return {};
    try { return readPng(readFile(file)); } catch (const std::exception &) { return {}; }
}
void saveAccountPicture(const std::string &account, const Bitmap &p) {
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    image.width = png_uint_32(p.width);
    image.height = png_uint_32(p.height);
    image.format = PNG_FORMAT_RGB;
    if (!png_image_write_to_file(&image, pictureFile(account).c_str(), 0, p.rgb.data(), 0, nullptr)) throw std::runtime_error(image.message);
}
void removeAccountPicture(const std::string &account) { unlink(pictureFile(account).c_str()); }

Task<Bitmap> cropDialog(Bitmap picture) {
    const char *s = "AccountPictureDialog";
    constexpr int size = 300;
    ui::Dialog d(tr(s, "Form.Text"));
    d.body.add(ui::label(d.body.form, tr("Motif", "CropHint"), ui::Font::Body, ui::Tone::Muted, 60));
    Widget holder = ui::make(xmFormWidgetClass, d.body.form);
    Widget area = ui::make(xmDrawingAreaWidgetClass, holder, ui::Args()(XmNwidth, size)(XmNheight, size)(XmNresizePolicy, XmRESIZE_NONE)(XmNleftAttachment, XmATTACH_POSITION)(XmNleftPosition, 50)(XmNleftOffset, -size / 2)(XmNtopAttachment, XmATTACH_FORM)(XmNbottomAttachment, XmATTACH_FORM));
    d.body.add(holder);
    double shortest = std::min(picture.width, picture.height), cx = picture.width / 2.0, cy = picture.height / 2.0, side = shortest;
    Pixmap shown = None;
    int fromX = 0, fromY = 0;
    auto draw = [&] {
        cx = std::clamp(cx, side / 2, picture.width - side / 2);
        cy = std::clamp(cy, side / 2, picture.height - side / 2);
        if (shown) XFreePixmap(XtDisplay(area), shown);
        shown = makePixmap(picture.crop(cx - side / 2, cy - side / 2, side, size));
        if (shown && XtIsRealized(area)) XCopyArea(XtDisplay(area), shown, XtWindow(area), DefaultGCOfScreen(XtScreen(area)), 0, 0, size, size, 0, 0);
    };
    draw();
    ui::on(area, XmNexposeCallback, [&](XtPointer) { if (shown) XCopyArea(XtDisplay(area), shown, XtWindow(area), DefaultGCOfScreen(XtScreen(area)), 0, 0, size, size, 0, 0); });
    d.body.add(ui::wheel(d.body.form, 100, 500, 100, [&](int value) { side = shortest * 100 / std::max(100, value); draw(); }));
    struct Drag { std::function<void(int, int, bool)> move; } drag{[&](int x, int y, bool start) {
        if (!start) { cx -= (x - fromX) * side / size; cy -= (y - fromY) * side / size; draw(); }
        fromX = x;
        fromY = y;
    }};
    XtAddEventHandler(area, ButtonPressMask | Button1MotionMask, False, [](Widget, XtPointer p, XEvent *e, Boolean *) {
        auto t = static_cast<Drag *>(p);
        if (e->type == ButtonPress && e->xbutton.button == 1) t->move(e->xbutton.x, e->xbutton.y, true);
        else if (e->type == MotionNotify) t->move(e->xmotion.x, e->xmotion.y, false);
    }, &drag);
    d.buttons(tr(s, "btnOk.Text"), tr("ImagePropertiesDialog", "btnCancel.Text"));
    bool ok = co_await d.run();
    if (shown) XFreePixmap(XtDisplay(ui::top), shown);
    co_return ok ? picture.crop(cx - side / 2, cy - side / 2, side, 192) : Bitmap();
}
