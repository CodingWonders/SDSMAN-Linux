// SPDX-License-Identifier: GPL-3.0-or-later
// A list with sortable columns and multiple selection. Its rows are JSON objects. Setting the
// items again keeps the selection, the sort order and the scroll position.
#pragma once
#include "ui.hpp"

namespace sds {

struct Column {
    std::string title;
    std::function<std::string(const Json &)> text;
    std::function<Json(const Json &)> sort;               // default: the text; numbers sort as numbers
    std::function<const char *(const Json &)> css;        // success, warning, error, accent
    bool mono = false, expand = false;
};

class Grid {
public:
    // key: the member that identifies a row.
    Grid(std::string key, std::vector<Column> columns, const std::string &empty_title, bool single = false);
    ~Grid();
    Grid(const Grid &) = delete;

    GtkWidget *widget;                     // the list, or the empty page
    void set_items(const Json::Array &items);
    void set_filter(std::function<bool(const Json &)> keep); // none: every row
    size_t count() const;                  // rows shown
    std::vector<Json> all() const;         // every row, in the order they came
    std::vector<Json> selected() const;    // in the order they are shown
    Json single() const;                   // the selected row, if it is only one
    void select_all(bool on);
    void select_key(const std::string &value);
    std::function<void()> selection_changed, activated;
    void set_menu(GMenuModel *menu);       // on a right click
    // Lets the selected rows be dragged; the drop side asks for "sds-drag".
    void set_draggable(std::function<void(bool started)> f);
    std::string empty_title;
    void update_empty(const char *icon = nullptr);
    GtkWidget *view() const { return view_; }

private:
    GtkWidget *view_, *status_, *stack_;
    GListStore *store_;
    GtkFilterListModel *filtered_;
    GtkSelectionModel *model_;
    GtkCustomFilter *filter_;
    GtkWidget *menu_ = nullptr;
    std::string key_;
    bool loading_ = false;
    std::vector<std::shared_ptr<Column>> columns_;
};

// Row object, for models outside a Grid.
GObject *row_new(const Json &value);
const Json &row_json(gpointer row);

} // namespace sds
