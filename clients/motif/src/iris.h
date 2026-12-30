// Controls of the IRIX desktop, for when the client runs on the one of MaXX.
#pragma once
#include "ui.h"

namespace ui {
// A field for the name of a file and a button. On MaXX the field is its File Finder.
struct FileFinder { Widget row = nullptr, field = nullptr; std::function<void(const std::string &path)> show; };
FileFinder fileFinder(Widget parent, std::function<void(std::string folder)> went = {}); // `went`: a folder was dropped, or picked in its path
Widget fileRow(Widget parent, Widget *field, const std::string &buttonText, Action browse);
// A drop pocket alone; null when it is not for this desktop.
struct Pocket;
using PocketPtr = std::shared_ptr<Pocket>;
PocketPtr dropPocket(Widget parent, std::function<void(std::string path)> dropped);
Widget pocketWidget(const PocketPtr &pocket);
void showInPocket(const PocketPtr &pocket, const std::string &path); // "": empty
Widget besidePocket(Widget parent, const std::function<Widget(Widget)> &create); // centered at the height of a pocket

bool handleDrop(XEvent &event); // true when the event belonged to a drag

// A thumbwheel where the MaXX libraries are in use, otherwise a scale.
Widget wheel(Widget parent, int minimum, int maximum, int value, std::function<void(int)> changed);
} // namespace ui
