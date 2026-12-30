// The drop pocket and the File Finder of MaXXvue, behind plain functions. This is a module of its
// own, so that the client itself needs nothing of MaXX; src/iris.cpp loads it where the MaXX
// libraries are in use.
#include "Vue/Grafix/UI/Sg/SgFinder.h"
#include "Vue/UI/Event/PropertyChangeEvent.h"
#include <exception>
#include <memory>

namespace {
class FilePocket : public Vue::SgDropPocket {
public:
    using SgDropPocket::SgDropPocket;
    // Dragging out of it needs a window of MaXXvue around it.
    [[nodiscard]] bool canStartDrag() const override { return false; }
};
struct Part : Vue::EventSink {
    std::unique_ptr<FilePocket> alone;
    std::unique_ptr<Vue::SgFinder> finder;
    void (*picked)(void *, const char *) = nullptr; // a folder of the path bar or of the history
    void *data = nullptr;
    Pixel usual = 0;

    Vue::SgDropPocket *pocket() const {
        return alone ? alone.get() : static_cast<Vue::SgDropPocket *>(finder->getChildComponent(Vue::FinderWidget::DropPocket));
    }
    Vue::SgZoomBarText *text() const { return static_cast<Vue::SgZoomBarText *>(finder->getChildComponent(Vue::FinderWidget::TextField)); }
    Vue::XComponent *whole() const { return alone ? static_cast<Vue::XComponent *>(alone.get()) : finder.get(); }
    void queue(const Vue::Shared<Vue::Event> &event) override {
        auto change = dynamic_cast<const Vue::PropertyChangeEvent *>(event.get());
        if (change && picked && (change->getPropertyName() == "NewDirectoryPath" || change->getPropertyName() == Vue::SgFinder::TextPickedProperty)) picked(data, change->getPropertyValue().c_str());
    }
};
Part *part(void *p) { return static_cast<Part *>(p); }
} // namespace

extern "C" {
void *sdsman_pocket_create(Widget parent) try {
    auto p = std::make_unique<Part>();
    p->alone = std::make_unique<FilePocket>("dropPocket", parent);
    p->alone->build();
    p->alone->manage();
    return p.release();
} catch (const std::exception &) { return nullptr; }

void *sdsman_finder_create(Widget parent, void (*picked)(void *, const char *), void *data) try {
    auto p = std::make_unique<Part>();
    p->picked = picked;
    p->data = data;
    p->finder = std::make_unique<Vue::SgFinder>("finder", parent);
    p->finder->setEventSink(p.get());
    p->finder->build();
    p->finder->setDirectoryOnly(false);
    p->finder->manage();
    for (auto child : {Vue::FinderWidget::DropPocket, Vue::FinderWidget::TextField, Vue::FinderWidget::History})
        if (auto c = p->finder->getChildComponent(child)) c->setEventSink(p.get());
    if (!p->pocket() || !p->text() || !p->text()->getPrincipalWidget()) return nullptr;
    return p.release();
} catch (const std::exception &) { return nullptr; }

void sdsman_part_start(void *p) try { // once its window is there
    part(p)->whole()->realize();
    part(p)->whole()->show();
    part(p)->pocket()->requestRedraw();
    XtVaGetValues(part(p)->pocket()->getPrincipalWidget(), XtNbackground, &part(p)->usual, nullptr);
} catch (const std::exception &) {}

Widget sdsman_part_widget(void *p) { return part(p)->whole()->getBaseWidget(); }
Widget sdsman_finder_text(void *p) { return part(p)->text()->getPrincipalWidget(); }

// The icon of the file; in a finder also its folder, for the path bar and the history.
void sdsman_part_file(void *p, const char *path) try {
    if (part(p)->finder && *path) {
        std::filesystem::path file = path;
        std::error_code ec;
        part(p)->finder->setPath(std::filesystem::is_directory(file, ec) ? file : file.parent_path());
        part(p)->finder->setText(path);
    }
    part(p)->pocket()->setFilePath(path);
    part(p)->pocket()->requestRedraw();
} catch (const std::exception &) {}

void sdsman_part_highlight(void *p, int on, Pixel pixel) {
    part(p)->pocket()->setBackground(on ? pixel : part(p)->usual);
    part(p)->pocket()->requestRedraw();
}
void sdsman_part_delete(void *p) { delete part(p); }
}
