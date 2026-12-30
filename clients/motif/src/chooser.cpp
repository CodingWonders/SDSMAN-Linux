// Chooses a file as the File Selection dialog of the IRIX desktop does: one list with the folders and
// the files, the File Finder below it, and a dialog of its own for the filter.
#include "iris.h"
#include <Xm/XmAll.h>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fnmatch.h>
#include <sstream>
#include <unistd.h>

namespace fs = std::filesystem;
namespace ui {
static std::string &lastFolder() { static std::string folder = getenv("HOME") ? getenv("HOME") : "/"; return folder; }
void browseFrom(const std::string &path) {
    std::error_code ec;
    fs::path p = path;
    if (!fs::is_directory(p, ec)) p = p.parent_path();
    if (p.is_absolute() && fs::is_directory(p, ec)) lastFolder() = p.string();
}
namespace {
std::string own(const char *key) { return tr("Motif", key); }
bool matches(const std::string &name, const std::string &patterns) {
    std::istringstream words(patterns);
    bool any = false;
    for (std::string word; words >> word; any = true) if (!fnmatch(word.c_str(), name.c_str(), FNM_CASEFOLD)) return true;
    return !any;
}
Task<std::string> askFilter(std::string pattern) {
    Dialog d(own("ChooserFilter"));
    Fields f(d.body.form);
    f.text("pattern", own("ChooserPattern"), pattern).done();
    d.body.add(f.form());
    d.buttons(own("ChooserFilter"), tr("MessageBox", "Cancel.Button"));
    d.width = 480;
    bool good = co_await d.run();
    co_return good ? f.str("pattern") : pattern;
}
// `name`: of a file to save; empty to open one.
Task<std::string> choose(std::string purpose, std::string pattern, std::string name) {
    struct Entry { std::string name; bool folder; };
    std::string folder = lastFolder(), chosen, written; // `written`: not typed, so the list stays whole
    std::vector<Entry> all, shown;
    bool filling = false, saving = !name.empty();
    Dialog d("", true, Kind::FileSelection);
    d.body.add(label(d.body.form, purpose, Font::Heading));
    Box head = Box::row(d.body.form);
    head.add(label(head.form, own("ChooserFiles"), Font::Bold), true);
    Action again;
    Widget hidden = head.add(toggle(head.form, own("ChooserHidden"), false, [&] { again(); }));
    head.done();
    d.body.add(head.form);
    Args a;
    XmFontList font = fontList(Font::Body);
    a(XmNfontList, font)(XmNrenderTable, font)(XmNvisibleItemCount, 14)(XmNselectionPolicy, XmBROWSE_SELECT)(XmNlistSizePolicy, XmCONSTANT)(XmNscrollBarDisplayPolicy, XmSTATIC)(XmNwidth, scaled(560));
    Widget list = XmCreateScrolledList(d.body.form, const_cast<char *>("list"), a.list.data(), Cardinal(a.list.size()));
    XtManageChild(list);
    d.body.add(XtParent(list), true);
    d.body.add(label(d.body.form, own(saving ? "ChooserNewName" : "ChooserName"), Font::Bold));
    FileFinder finder = fileFinder(d.body.form, [&](std::string path) { browseFrom(path); folder = lastFolder(); again(); });
    d.body.add(finder.row);

    // The names that begin like the one that is typed; the parent folder is always there.
    auto show = [&](const std::string &start) {
        shown.clear();
        if (folder != "/") shown.push_back({"..", true});
        for (auto &e : all) if (!strncasecmp(e.name.c_str(), start.c_str(), start.size())) shown.push_back(e);
        XmListDeleteAllItems(list);
        for (auto &e : shown) XmListAddItemUnselected(list, Text(e.name == ".." ? ".. [" + own("ChooserParent") + "]" : e.folder ? e.name + "/" : e.name).s, 0);
    };
    auto read = [&] {
        all.clear();
        std::error_code ec;
        bool everything = isSet(hidden);
        for (fs::directory_iterator i(folder, fs::directory_options::skip_permission_denied, ec), end; !ec && i != end; i.increment(ec)) {
            std::error_code e;
            std::string file = i->path().filename().string();
            bool isFolder = i->is_directory(e);
            if ((!everything && file[0] == '.') || (!isFolder && !matches(file, pattern))) continue;
            all.push_back({file, isFolder});
        }
        std::sort(all.begin(), all.end(), [](auto &x, auto &y) { return x.folder != y.folder ? x.folder : strcasecmp(x.name.c_str(), y.name.c_str()) < 0; });
        show("");
    };
    auto join = [&](const std::string &file) { return folder == "/" ? "/" + file : folder + "/" + file; };
    auto write = [&](const std::string &path) {
        filling = true;
        written = path;
        finder.show(path);
        filling = false;
        XmTextSetInsertionPosition(finder.field, XmTextGetLastPosition(finder.field));
    };
    auto enter = [&](const std::string &where) {
        std::error_code ec;
        if (!fs::is_directory(where, ec)) throw std::runtime_error(where + "\n" + strerror(ENOTDIR));
        if (access(where.c_str(), R_OK | X_OK)) throw std::runtime_error(where + "\n" + strerror(errno));
        folder = fs::path(where).lexically_normal().string();
        while (folder.size() > 1 && folder.back() == '/') folder.pop_back();
        lastFolder() = folder;
        read();
        write(saving ? join(name) : join(""));
    };
    again = [&] { try { enter(folder); } catch (const std::exception &) {} };
    auto pick = [&](int position, bool activate) {
        if (position < 1 || size_t(position) > shown.size()) return;
        Entry e = shown[size_t(position - 1)];
        std::string path = e.name == ".." ? fs::path(folder).parent_path().string() : join(e.name);
        if (e.folder && !activate) { chosen = path; return; }
        chosen.clear();
        if (e.folder) start([&, path]() -> Task<> { enter(path); co_return; });
        else {
            write(path);
            if (saving) name = e.name;
            if (activate) d.press();
        }
    };
    on(list, XmNbrowseSelectionCallback, [&](XtPointer c) { pick(static_cast<XmListCallbackStruct *>(c)->item_position, false); });
    on(list, XmNdefaultActionCallback, [&](XtPointer c) { runLater(0, [&, gone = d.gone(), n = static_cast<XmListCallbackStruct *>(c)->item_position] { if (!*gone) pick(n, true); }); });
    on(finder.field, XmNvalueChangedCallback, [&](XtPointer) {
        std::string text = textOf(finder.field);
        if (filling) return;
        if (text == written) { show(""); return; } // the File Finder sets it once more, later
        chosen.clear();
        std::error_code ec;
        size_t slash = text.rfind('/');
        if (slash == std::string::npos) { show(text); return; }
        std::string where = slash ? text.substr(0, slash) : "/", start = text.substr(slash + 1);
        if (where != folder && fs::is_directory(where, ec)) { folder = where; read(); }
        if (where == folder) show(start);
        if (saving && !start.empty()) name = start;
    });
    d.extraButton(own("ChooserFilter"), [&] {
        ui::start([&]() -> Task<> { pattern = trim(co_await askFilter(pattern)); again(); });
    });
    d.buttons(saving ? tr("AclEditorDialog", "btnOk.Text") : own("ChooserOpen"), tr("MessageBox", "Cancel.Button"));
    std::string result;
    d.accept = [&]() -> Task<bool> {
        std::string path = chosen.empty() ? trim(textOf(finder.field)) : chosen;
        chosen.clear();
        if (path.empty()) co_return false;
        if (path[0] == '~' && (path.size() == 1 || path[1] == '/') && getenv("HOME")) path = getenv("HOME") + path.substr(1);
        if (path[0] != '/') path = join(path);
        std::error_code ec;
        if (fs::is_directory(path, ec)) { enter(path); co_return false; }
        if (saving) {
            if (!fs::is_directory(fs::path(path).parent_path(), ec)) throw std::runtime_error(fs::path(path).parent_path().string() + "\n" + strerror(ENOENT));
            if (fs::exists(path, ec)) {
                bool replace = co_await confirm(trf("Motif", "Overwrite", path), tr("ImageReplaceDialog", "btnOk.Text"));
                if (!replace) co_return false;
            }
        } else if (!fs::is_regular_file(path, ec)) throw std::runtime_error(path + "\n" + strerror(ENOENT));
        browseFrom(path);
        result = path;
        co_return true;
    };
    again();
    d.width = 620;
    runLater(100, [&, gone = d.gone()] { if (!*gone) focus(finder.field); });
    co_await d.run();
    co_return result;
}
} // namespace
Task<std::string> openFile(std::string purpose, std::string pattern) { return choose(purpose, pattern, ""); }
Task<std::string> saveFile(std::string purpose, std::string name, std::string pattern) { return choose(purpose, pattern, name); }
} // namespace ui
