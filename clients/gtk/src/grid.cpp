// SPDX-License-Identifier: GPL-3.0-or-later
#include "grid.hpp"
#include <map>

// The row object: its JSON, and a signal when it changes in place.
struct SdsRow { GObject parent; sds::Json *value; };
struct SdsRowClass { GObjectClass parent; };
G_DEFINE_TYPE(SdsRow, sds_row, G_TYPE_OBJECT)
static guint row_changed;
static void sds_row_init(SdsRow *r) { r->value = new sds::Json; }
static void sds_row_class_init(SdsRowClass *c) {
    G_OBJECT_CLASS(c)->finalize = [](GObject *o) {
        delete reinterpret_cast<SdsRow *>(o)->value;
        G_OBJECT_CLASS(sds_row_parent_class)->finalize(o);
    };
    row_changed = g_signal_new("changed", sds_row_get_type(), G_SIGNAL_RUN_LAST, 0, nullptr, nullptr, nullptr, G_TYPE_NONE, 0);
}

namespace sds {

GObject *row_new(const Json &value) {
    auto *r = static_cast<SdsRow *>(g_object_new(sds_row_get_type(), nullptr));
    *r->value = value;
    return G_OBJECT(r);
}
const Json &row_json(gpointer row) { return *static_cast<SdsRow *>(row)->value; }

static void show_cell(GtkWidget *label, const Column &c, const Json &row) {
    std::string text = c.text(row);
    gtk_label_set_text(GTK_LABEL(label), text.c_str());
    // Short values are never cut: when there is no room for all columns the list scrolls sideways.
    gtk_label_set_width_chars(GTK_LABEL(label), int(std::min<glong>(g_utf8_strlen(text.c_str(), -1), c.expand ? 16 : 36)));
    gtk_widget_set_tooltip_text(label, text.size() > 24 ? text.c_str() : nullptr);
    for (auto *k : {"success", "warning", "error", "accent"}) gtk_widget_remove_css_class(label, k);
    if (c.css)
        if (auto *k = c.css(row)) gtk_widget_add_css_class(label, k);
}

static int compare(const Json &a, const Json &b) {
    if (a.is_number() && b.is_number()) return a.num() < b.num() ? -1 : a.num() > b.num();
    return g_utf8_collate(lower(a.str()).c_str(), lower(b.str()).c_str());
}

static GtkColumnViewColumn *make_column(std::shared_ptr<Column> c) {
    GtkListItemFactory *f = gtk_signal_list_item_factory_new();
    auto item_of = [](const GValue *v) { return GTK_LIST_ITEM(g_value_get_object(v)); };
    on(f, "setup", [c, item_of](const GValue *v, GValue *) {
        GtkWidget *l = label("", nullptr, false);
        gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
        gtk_label_set_width_chars(GTK_LABEL(l), 4);
        gtk_label_set_max_width_chars(GTK_LABEL(l), 34);
        if (c->mono) gtk_widget_add_css_class(l, "monospace");
        if (c->mono) gtk_widget_add_css_class(l, "caption");
        gtk_list_item_set_child(item_of(v), l);
    });
    on(f, "bind", [c, item_of](const GValue *v, GValue *) {
        GtkListItem *i = item_of(v);
        GtkWidget *l = gtk_list_item_get_child(i);
        gpointer row = gtk_list_item_get_item(i);
        show_cell(l, *c, row_json(row));
        g_object_set_data(G_OBJECT(l), "sds-row", row);
        gulong id = on(row, "changed", [l, c, row] { show_cell(l, *c, row_json(row)); });
        g_object_set_data(G_OBJECT(i), "sds-changed", GSIZE_TO_POINTER(id));
    });
    on(f, "unbind", [item_of](const GValue *v, GValue *) {
        GtkListItem *i = item_of(v);
        if (gulong id = GPOINTER_TO_SIZE(g_object_steal_data(G_OBJECT(i), "sds-changed"))) g_signal_handler_disconnect(gtk_list_item_get_item(i), id);
    });
    GtkColumnViewColumn *col = gtk_column_view_column_new(c->title.c_str(), f);
    GtkSorter *s = GTK_SORTER(gtk_custom_sorter_new([](gconstpointer a, gconstpointer b, gpointer p) {
        auto &c = **static_cast<std::shared_ptr<Column> *>(p);
        auto &x = *static_cast<const SdsRow *>(a)->value, &y = *static_cast<const SdsRow *>(b)->value;
        return c.sort ? compare(c.sort(x), c.sort(y)) : compare(c.text(x), c.text(y));
    }, new std::shared_ptr<Column>(c), [](gpointer p) { delete static_cast<std::shared_ptr<Column> *>(p); }));
    gtk_column_view_column_set_sorter(col, s);
    g_object_unref(s);
    gtk_column_view_column_set_resizable(col, TRUE);
    gtk_column_view_column_set_expand(col, c->expand);
    return col;
}

Grid::Grid(std::string key, std::vector<Column> columns, const std::string &empty, bool single) : empty_title(empty), key_(std::move(key)) {
    store_ = g_list_store_new(sds_row_get_type());
    filter_ = gtk_custom_filter_new(nullptr, nullptr, nullptr);
    filtered_ = gtk_filter_list_model_new(G_LIST_MODEL(g_object_ref(store_)), GTK_FILTER(g_object_ref(filter_)));
    view_ = gtk_column_view_new(nullptr);
    for (auto &c : columns) {
        columns_.push_back(std::make_shared<Column>(std::move(c)));
        GtkColumnViewColumn *col = make_column(columns_.back());
        gtk_column_view_append_column(GTK_COLUMN_VIEW(view_), col);
        g_object_unref(col);
    }
    GtkSorter *sorter = gtk_column_view_get_sorter(GTK_COLUMN_VIEW(view_));
    GtkSortListModel *sorted = gtk_sort_list_model_new(G_LIST_MODEL(g_object_ref(filtered_)), sorter ? GTK_SORTER(g_object_ref(sorter)) : nullptr);
    if (single) {
        GtkSingleSelection *s = gtk_single_selection_new(G_LIST_MODEL(sorted));
        gtk_single_selection_set_autoselect(s, FALSE);
        gtk_single_selection_set_can_unselect(s, TRUE);
        model_ = GTK_SELECTION_MODEL(s);
    } else model_ = GTK_SELECTION_MODEL(gtk_multi_selection_new(G_LIST_MODEL(sorted)));
    gtk_column_view_set_model(GTK_COLUMN_VIEW(view_), model_);
    gtk_column_view_set_enable_rubberband(GTK_COLUMN_VIEW(view_), !single);
    gtk_column_view_set_show_row_separators(GTK_COLUMN_VIEW(view_), TRUE);
    gtk_widget_add_css_class(view_, "data-table");
    on(model_, "selection-changed", [this] { if (!loading_ && selection_changed) selection_changed(); });
    on(view_, "activate", [this](const GValue *v, GValue *) {
        guint at = g_value_get_uint(v);
        if (!gtk_selection_model_is_selected(model_, at)) gtk_selection_model_select_item(model_, at, TRUE);
        if (activated) activated();
    });
    GtkWidget *s = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(s), view_);
    status_ = adw_status_page_new();
    gtk_widget_add_css_class(status_, "compact");
    stack_ = gtk_stack_new();
    gtk_stack_add_named(GTK_STACK(stack_), s, "list");
    gtk_stack_add_named(GTK_STACK(stack_), status_, "empty");
    widget = adw_bin_new(); // holds the context menu too: a stack with a child that is not a page of it never finishes closing
    adw_bin_set_child(ADW_BIN(widget), stack_);
    gtk_widget_set_vexpand(widget, TRUE);
}

Grid::~Grid() {
    // The widgets can live a little longer than this object.
    g_signal_handlers_disconnect_matched(model_, G_SIGNAL_MATCH_ID, g_signal_lookup("selection-changed", GTK_TYPE_SELECTION_MODEL), 0, nullptr, nullptr, nullptr);
    g_object_unref(store_);
    g_object_unref(filtered_);
    g_object_unref(filter_);
}

void Grid::update_empty(const char *icon) {
    if (icon) adw_status_page_set_icon_name(ADW_STATUS_PAGE(status_), icon);
    adw_status_page_set_description(ADW_STATUS_PAGE(status_), escape(empty_title).c_str());
    gtk_stack_set_visible_child_name(GTK_STACK(stack_), count() ? "list" : "empty");
}

void Grid::set_items(const Json::Array &items) {
    std::map<std::string, const Json *> fresh;
    for (auto &i : items) fresh[i[key_].str()] = &i;
    loading_ = true;
    bool resort = false;
    // Rows that stay are changed in place, so that they keep the selection and nothing flickers.
    for (guint n = g_list_model_get_n_items(G_LIST_MODEL(store_)); n-- > 0;) {
        auto *r = static_cast<SdsRow *>(g_list_model_get_item(G_LIST_MODEL(store_), n));
        auto f = fresh.find((*r->value)[key_].str());
        if (f == fresh.end()) g_list_store_remove(store_, n);
        else {
            if (!(*r->value == *f->second)) {
                *r->value = *f->second;
                g_signal_emit(r, row_changed, 0);
                resort = true;
            }
            fresh.erase(f);
        }
        g_object_unref(r);
    }
    // New ones go where the server put them.
    if (!fresh.empty()) {
        GPtrArray *add = g_ptr_array_new_with_free_func(g_object_unref);
        guint at = 0, size = g_list_model_get_n_items(G_LIST_MODEL(store_));
        for (auto &i : items) {
            if (fresh.contains(i[key_].str())) { g_ptr_array_add(add, row_new(i)); continue; }
            if (add->len) {
                g_list_store_splice(store_, at, 0, add->pdata, add->len);
                at += add->len;
                size += add->len;
                g_ptr_array_set_size(add, 0);
            }
            at = std::min(at + 1, size);
        }
        if (add->len) g_list_store_splice(store_, at, 0, add->pdata, add->len);
        g_ptr_array_unref(add);
    }
    if (resort) {
        gtk_filter_changed(GTK_FILTER(filter_), GTK_FILTER_CHANGE_DIFFERENT);
        if (GtkSorter *s = gtk_column_view_get_sorter(GTK_COLUMN_VIEW(view_))) gtk_sorter_changed(s, GTK_SORTER_CHANGE_DIFFERENT);
    }
    loading_ = false;
    update_empty();
    if (selection_changed) selection_changed();
}

void Grid::set_filter(std::function<bool(const Json &)> keep) {
    using F = std::function<bool(const Json &)>;
    if (!keep) gtk_custom_filter_set_filter_func(filter_, nullptr, nullptr, nullptr);
    else gtk_custom_filter_set_filter_func(filter_, [](gpointer row, gpointer f) -> gboolean { return (*static_cast<F *>(f))(row_json(row)); },
                                           new F(std::move(keep)), [](gpointer f) { delete static_cast<F *>(f); });
    update_empty();
}

size_t Grid::count() const { return g_list_model_get_n_items(G_LIST_MODEL(model_)); }
std::vector<Json> Grid::all() const {
    std::vector<Json> r;
    for (guint i = 0; i < g_list_model_get_n_items(G_LIST_MODEL(store_)); i++) {
        gpointer o = g_list_model_get_item(G_LIST_MODEL(store_), i);
        r.push_back(row_json(o));
        g_object_unref(o);
    }
    return r;
}
std::vector<Json> Grid::selected() const {
    std::vector<Json> r;
    GtkBitset *b = gtk_selection_model_get_selection(model_);
    for (guint64 i = 0; i < gtk_bitset_get_size(b); i++) {
        gpointer o = g_list_model_get_item(G_LIST_MODEL(model_), gtk_bitset_get_nth(b, guint(i)));
        if (!o) continue;
        r.push_back(row_json(o));
        g_object_unref(o);
    }
    gtk_bitset_unref(b);
    return r;
}
Json Grid::single() const {
    auto s = selected();
    return s.size() == 1 ? s[0] : Json();
}
void Grid::select_all(bool on) {
    if (on) gtk_selection_model_select_all(model_);
    else gtk_selection_model_unselect_all(model_);
}
void Grid::select_key(const std::string &value) {
    for (guint i = 0; i < count(); i++) {
        gpointer o = g_list_model_get_item(G_LIST_MODEL(model_), i);
        if (row_json(o)[key_].str() == value) gtk_selection_model_select_item(model_, i, TRUE);
        g_object_unref(o);
    }
}

// The row under a point: GTK does not say, so look for the widget that a cell bound.
static bool on_row(GtkWidget *view, double x, double y) {
    GtkWidget *w = gtk_widget_pick(view, x, y, GTK_PICK_DEFAULT);
    while (w && w != view) {
        if (g_strcmp0(gtk_widget_get_css_name(w), "row") == 0) return true;
        w = gtk_widget_get_parent(w);
    }
    return false;
}

void Grid::set_menu(GMenuModel *menu) {
    menu_ = gtk_popover_menu_new_from_model(menu);
    gtk_popover_set_has_arrow(GTK_POPOVER(menu_), FALSE);
    gtk_widget_set_halign(menu_, GTK_ALIGN_START);
    // The column view does not lay out popovers of others: the bin around it is a parent that does.
    gtk_widget_set_parent(menu_, widget);
    on(widget, "destroy", [this] { if (menu_) gtk_widget_unparent(menu_); menu_ = nullptr; });
    GtkGesture *g = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(g), GDK_BUTTON_SECONDARY);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(g), GTK_PHASE_CAPTURE);
    on(g, "pressed", [this, g](const GValue *v, GValue *) {
        double x = g_value_get_double(v + 1), y = g_value_get_double(v + 2);
        if (!on_row(view_, x, y)) return;
        // Outside the selection, the row under the pointer becomes the selection, as a click does.
        GtkWidget *w = gtk_widget_pick(view_, x, y, GTK_PICK_DEFAULT);
        while (w && g_strcmp0(gtk_widget_get_css_name(w), "row") != 0) w = gtk_widget_get_parent(w);
        if (w && !(gtk_widget_get_state_flags(w) & GTK_STATE_FLAG_SELECTED)) {
            GtkWidget *cell = gtk_widget_get_first_child(w);
            for (guint i = 0; i < count(); i++) {
                gpointer o = g_list_model_get_item(G_LIST_MODEL(model_), i);
                GtkWidget *l = cell ? gtk_widget_get_first_child(cell) : nullptr;
                bool hit = l && g_object_get_data(G_OBJECT(l), "sds-row") == o;
                g_object_unref(o);
                if (hit) { gtk_selection_model_select_item(model_, i, TRUE); break; }
            }
        }
        graphene_point_t in = GRAPHENE_POINT_INIT(float(x), float(y)), out;
        if (!gtk_widget_compute_point(view_, widget, &in, &out)) return;
        GdkRectangle at = {int(out.x), int(out.y), 1, 1};
        gtk_popover_set_pointing_to(GTK_POPOVER(menu_), &at);
        gtk_popover_popup(GTK_POPOVER(menu_));
        gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
    });
    gtk_widget_add_controller(view_, GTK_EVENT_CONTROLLER(g));
}

void Grid::set_draggable(std::function<void(bool)> f) {
    GtkDragSource *d = gtk_drag_source_new();
    gtk_drag_source_set_actions(d, GdkDragAction(GDK_ACTION_COPY | GDK_ACTION_MOVE));
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(d), GTK_PHASE_CAPTURE);
    on(d, "prepare", [this](const GValue *v, GValue *result) {
        if (selected().empty() || !on_row(view_, g_value_get_double(v), g_value_get_double(v + 1))) return;
        g_value_take_object(result, gdk_content_provider_new_typed(G_TYPE_STRING, "sds-drag"));
    });
    on(d, "drag-begin", [this, d, f] {
        GtkWidget *l = label(std::to_string(selected().size()), "heading");
        margins(l, 12);
        gtk_drag_icon_set_child(GTK_DRAG_ICON(gtk_drag_icon_get_for_drag(gtk_drag_source_get_drag(d))), l);
        f(true);
    });
    on(d, "drag-end", [f] { f(false); });
    gtk_widget_add_controller(view_, GTK_EVENT_CONTROLLER(d));
}

} // namespace sds
