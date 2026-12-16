// This file Copyright © Transmission authors and contributors.
// It may be used under the MIT (SPDX: MIT) license.
// License text can be found in the licenses/ folder.

#include "MainWindow.h"

#include "Actions.h"
#include "FilterBar.h"
#include "Prefs.h"
#include "Session.h"
#include "Torrent.h"
#include "Utils.h"
#include <adwaita.h>

#include <libtransmission-app/display-modes.h>

#include <libtransmission/transmission.h>
#include <libtransmission/values.h>

#include <gdkmm/cursor.h>
#include <giomm/menu.h>
#include <giomm/menuitem.h>
#include <giomm/menumodel.h>
#include <giomm/simpleaction.h>
#include <giomm/simpleactiongroup.h>
#include <glibmm/i18n.h>
#include <glibmm/main.h>
#include <glibmm/miscutils.h>
#include <glibmm/ustring.h>
#include <glibmm/variant.h>
#include <gtkmm/actionbar.h>
#include <gtkmm/button.h>
#include <gtkmm/label.h>
#include <gtkmm/listitemfactory.h>
#include <gtkmm/listview.h>
#include <gtkmm/menubutton.h>
#include <gtkmm/multiselection.h>
#include <gtkmm/popovermenu.h>
#include <gtkmm/searchbar.h>
#include <gtkmm/searchentry.h>
#include <gtkmm/shortcut.h>
#include <gtkmm/shortcutaction.h>
#include <gtkmm/shortcutcontroller.h>
#include <gtkmm/shortcuttrigger.h>
#include <gtkmm/stack.h>
#include <gtkmm/togglebutton.h>
#include <gtkmm/widget.h>

#include <fmt/format.h>

#include <array>
#include <memory>
#include <string>

using namespace std::string_literals;
using namespace std::string_view_literals;
using namespace tr::Values;
using namespace tr::app;

using VariantInt = Glib::Variant<int>;
using VariantDouble = Glib::Variant<double>;
using VariantString = Glib::Variant<Glib::ustring>;

namespace
{

auto constexpr OptionsMenuActionGroupName = "options-menu"sv;
auto constexpr StatsMenuActionGroupName = "stats-menu"sv;
auto constexpr TorrentListActionGroupName = "torrent-list"sv;
auto constexpr ToggleTorrentActionName = "toggle"sv;

} // namespace

class MainWindow::Impl
{
    struct OptionMenuInfo
    {
        Glib::RefPtr<Gio::SimpleAction> action;
        Glib::RefPtr<Gio::MenuItem> on_item;
        Glib::RefPtr<Gio::Menu> section;
    };

public:
    Impl(
        MainWindow& window,
        Glib::RefPtr<Gtk::Builder> const& builder,
        Glib::RefPtr<Gio::ActionGroup> const& actions,
        Glib::RefPtr<Session> const& core);
    ~Impl();
    Impl(Impl&&) = delete;
    Impl(Impl const&) = delete;
    Impl& operator=(Impl const&) = delete;
    Impl& operator=(Impl&&) = delete;

    [[nodiscard]] Glib::RefPtr<Gtk::MultiSelection> get_selection() const
    {
        return selection_;
    }

    void refresh();

    void show_toast(Glib::ustring const& title);
    void show_closing_page(std::function<void()> const& on_quit_now);

    auto& signal_selection_changed()
    {
        return signal_selection_changed_;
    }

private:
    void init_view(Glib::RefPtr<FilterBar::Model> const& model);
    void init_menus(Glib::RefPtr<Gtk::Builder> const& builder);
    void init_search();
    void init_sidebar();

    void prefsChanged(tr_quark key);

    Glib::RefPtr<Gio::MenuModel> createOptionsMenu();
    Glib::RefPtr<Gio::MenuModel> createSpeedMenu(Glib::RefPtr<Gio::SimpleActionGroup> const& actions, tr_direction dir);
    Glib::RefPtr<Gio::MenuModel> createRatioMenu(Glib::RefPtr<Gio::SimpleActionGroup> const& actions);

    Glib::RefPtr<Gio::MenuModel> createStatsMenu();

    void on_popup_menu(double event_x, double event_y);
    void on_selection_changed();
    void on_toggle_torrent(tr_torrent_id_t id);

    void onSpeedToggled(std::string const& action_name, tr_direction dir, bool enabled);
    void onSpeedSet(tr_direction dir, int KBps);

    void onRatioToggled(std::string const& action_name, bool enabled);
    void onRatioSet(double ratio);

    void updateStats();
    void updateSpeeds();
    void update_view_state();

    void syncAltSpeedButton();
    void sync_sidebar_visibility();
    void on_sidebar_visibility_changed();

    void onOptionsClicked();
    void onAltSpeedToggledIdle();

    [[nodiscard]] bool is_sidebar_collapsed() const;

private:
    MainWindow& window_;
    Glib::RefPtr<Session> const core_;

    sigc::signal<void()> signal_selection_changed_;

    Glib::RefPtr<Gio::ActionGroup> options_actions_;

    std::array<OptionMenuInfo, 2> speed_menu_info_;
    OptionMenuInfo ratio_menu_info_;

    Glib::RefPtr<Gtk::ListItemFactory> item_factory_compact_;
    Glib::RefPtr<Gtk::ListItemFactory> item_factory_full_;
    Glib::RefPtr<Gtk::MultiSelection> selection_;

    AdwOverlaySplitView* split_view_ = nullptr;
    AdwWindowTitle* window_title_ = nullptr;
    AdwToastOverlay* toast_overlay_ = nullptr;

    Gtk::ListView* view_ = nullptr;
    Gtk::Stack* main_stack_ = nullptr;
    Gtk::SearchBar* search_bar_ = nullptr;
    Gtk::SearchEntry* search_entry_ = nullptr;
    Gtk::ActionBar* selection_bar_ = nullptr;
    Gtk::Widget* toolbar_ = nullptr;
    FilterBar* filter_ = nullptr;
    Gtk::Widget* status_ = nullptr;
    Gtk::Label* ul_lb_ = nullptr;
    Gtk::Label* dl_lb_ = nullptr;
    Gtk::Label* stats_lb_ = nullptr;
    Gtk::ToggleButton* alt_speed_button_ = nullptr;
    Gtk::PopoverMenu* popup_menu_ = nullptr;

    sigc::connection pref_handler_id_;
};

/***
****
***/

void MainWindow::Impl::on_popup_menu(double event_x, double event_y)
{
    if (popup_menu_ == nullptr)
    {
        auto const menu = gtr_action_get_object<Gio::Menu>("torrent-menu");

        popup_menu_ = Gtk::make_managed<Gtk::PopoverMenu>(menu, Gtk::PopoverMenu::Flags::NESTED);
        popup_menu_->set_parent(*view_);
        popup_menu_->set_has_arrow(false);
        popup_menu_->set_halign(view_->get_direction() == Gtk::TextDirection::RTL ? Gtk::Align::END : Gtk::Align::START);

        view_->signal_destroy().connect(
            [this]()
            {
                popup_menu_->unparent();
                popup_menu_ = nullptr;
            });
    }

    popup_menu_->set_pointing_to({ static_cast<int>(event_x), static_cast<int>(event_y), 1, 1 });
    popup_menu_->popup();
}

namespace
{

class GtrStrvBuilderDeleter
{
public:
    void operator()(GStrvBuilder* builder) const
    {
        if (builder != nullptr)
        {
            g_strv_builder_unref(builder);
        }
    }
};

using GtrStrvBuilderPtr = std::unique_ptr<GStrvBuilder, GtrStrvBuilderDeleter>;

// Builder closures and callbacks used by the torrent list item templates.
// They are looked up by name, so they must have C linkage-compatible signatures.

GStrv gtr_strv_join(GObject* /*object*/, GStrv lhs, GStrv rhs)
{
    auto const builder = GtrStrvBuilderPtr(g_strv_builder_new());
    if (builder == nullptr)
    {
        return nullptr;
    }

    g_strv_builder_addv(builder.get(), const_cast<char const**>(lhs)); // NOLINT(cppcoreguidelines-pro-type-const-cast)
    g_strv_builder_addv(builder.get(), const_cast<char const**>(rhs)); // NOLINT(cppcoreguidelines-pro-type-const-cast)

    return g_strv_builder_end(builder.get());
}

// `is_running` is the torrent's "sensitive" property: false when paused
char* gtr_torrent_toggle_icon_name(GObject* /*object*/, gboolean is_running)
{
    return g_strdup(is_running != FALSE ? "media-playback-pause-symbolic" : "media-playback-start-symbolic");
}

char* gtr_torrent_toggle_tooltip(GObject* /*object*/, gboolean is_running)
{
    return g_strdup(is_running != FALSE ? _("Pause") : _("Resume"));
}

void gtr_torrent_list_item_toggle(GtkButton* button, GtkListItem* list_item)
{
    auto* const item = gtk_list_item_get_item(list_item);
    if (item == nullptr)
    {
        return;
    }

    if (auto const* const torrent = dynamic_cast<Torrent const*>(Glib::wrap_auto(G_OBJECT(item), false)); torrent != nullptr)
    {
        auto const action_name = fmt::format("{}.{}", TorrentListActionGroupName, ToggleTorrentActionName);
        gtk_widget_activate_action(GTK_WIDGET(button), action_name.c_str(), "i", static_cast<gint32>(torrent->get_id()));
    }
}

} // namespace

void MainWindow::Impl::init_view(Glib::RefPtr<FilterBar::Model> const& model)
{
    auto const create_builder_list_item_factory = [](std::string const& filename)
    {
        auto builder_scope = Glib::wrap(G_OBJECT(gtk_builder_cscope_new()));
        auto* const cscope = GTK_BUILDER_CSCOPE(builder_scope->gobj());
        gtk_builder_cscope_add_callback(cscope, gtr_strv_join);
        gtk_builder_cscope_add_callback(cscope, gtr_torrent_toggle_icon_name);
        gtk_builder_cscope_add_callback(cscope, gtr_torrent_toggle_tooltip);
        gtk_builder_cscope_add_callback(cscope, gtr_torrent_list_item_toggle);

        return Glib::wrap(gtk_builder_list_item_factory_new_from_resource(
            GTK_BUILDER_SCOPE(builder_scope->gobj()),
            gtr_get_full_resource_path(filename).c_str()));
    };

    item_factory_compact_ = create_builder_list_item_factory("TorrentListItemCompact.ui"s);
    item_factory_full_ = create_builder_list_item_factory("TorrentListItemFull.ui"s);

    view_->signal_activate().connect([](guint /*position*/) { gtr_action_activate("show-torrent-properties"); });

    selection_ = Gtk::MultiSelection::create(model);
    selection_->signal_selection_changed().connect([this](guint /*position*/, guint /*n_items*/) { on_selection_changed(); });

    view_->set_factory(gtr_pref_flag_get(TR_KEY_compact_view) ? item_factory_compact_ : item_factory_full_);
    view_->set_model(selection_);

    auto list_actions = Gio::SimpleActionGroup::create();
    list_actions->add_action_with_parameter(
        std::string(ToggleTorrentActionName),
        VariantInt::variant_type(),
        [this](Glib::VariantBase const& value)
        { on_toggle_torrent(Glib::VariantBase::cast_dynamic<VariantInt>(value).get()); });
    window_.insert_action_group(std::string(TorrentListActionGroupName), list_actions);

    setup_item_view_button_event_handling(
        *view_,
        [this](guint /*button*/, TrGdkModifierType /*state*/, double view_x, double view_y, bool context_menu_requested)
        {
            return on_item_view_button_pressed(
                *view_,
                view_x,
                view_y,
                context_menu_requested,
                sigc::mem_fun(*this, &Impl::on_popup_menu));
        },
        [this](double view_x, double view_y) { return on_item_view_button_released(*view_, view_x, view_y); });

    // Selected items that get filtered out leave the selection without a selection-changed signal.
    selection_->signal_items_changed().connect(
        [this](guint /*position*/, guint /*removed*/, guint /*added*/)
        {
            update_view_state();
            on_selection_changed();
        });
    core_->get_model()->signal_items_changed().connect([this](guint /*position*/, guint /*removed*/, guint /*added*/)
                                                       { update_view_state(); });
}

void MainWindow::Impl::on_selection_changed()
{
    auto const has_selection = !selection_->get_selection()->is_empty();
    selection_bar_->set_revealed(has_selection);

    signal_selection_changed_.emit();
}

void MainWindow::Impl::on_toggle_torrent(tr_torrent_id_t const id)
{
    auto* const tor = core_->find_torrent(id);
    if (tor == nullptr)
    {
        return;
    }

    auto const method = tr_torrentStat(tor).activity == TR_STATUS_STOPPED ? TR_KEY_torrent_start : TR_KEY_torrent_stop;
    auto params = tr_variant::Map{ 1U };
    params.try_emplace(TR_KEY_ids, Session::to_variant({ id }));
    core_->exec(method, std::move(params));

    Glib::signal_idle().connect_once([core = core_]() { core->update(); });
}

void MainWindow::Impl::update_view_state()
{
    auto const total = core_->get_model()->get_n_items();
    auto const visible = selection_->get_n_items();

    main_stack_->set_visible_child(total == 0 ? "empty" : visible == 0 ? "no-results" : "list");

    auto subtitle = std::string{};
    if (total == 0)
    {
        subtitle = {};
    }
    else if (visible == total)
    {
        subtitle = fmt::format(
            fmt::runtime(ngettext("{count:L} Torrent", "{count:L} Torrents", total)),
            fmt::arg("count", total));
    }
    else
    {
        subtitle = fmt::format(
            fmt::runtime(ngettext("Showing {count:L} of {total:L} Torrent", "Showing {count:L} of {total:L} Torrents", total)),
            fmt::arg("count", visible),
            fmt::arg("total", total));
    }

    adw_window_title_set_subtitle(window_title_, subtitle.c_str());
}

void MainWindow::Impl::init_search()
{
    search_bar_->connect_entry(*search_entry_);
    search_bar_->set_key_capture_widget(window_);

    search_entry_->signal_search_changed().connect([this]() { filter_->set_search_text(search_entry_->get_text()); });
    search_entry_->signal_stop_search().connect([this]() { search_bar_->set_search_mode(false); });

    search_bar_->property_search_mode_enabled().signal_changed().connect(
        [this]()
        {
            if (!search_bar_->get_search_mode())
            {
                search_entry_->set_text({});
                view_->grab_focus();
            }
        });

    auto controller = Gtk::ShortcutController::create();
    controller->set_scope(Gtk::ShortcutScope::MANAGED);
    controller->add_shortcut(
        Gtk::Shortcut::create(
            Gtk::ShortcutTrigger::parse_string("<Control>f"),
            Gtk::CallbackAction::create(
                [this](Gtk::Widget& /*widget*/, Glib::VariantBase const& /*args*/)
                {
                    search_bar_->set_search_mode(true);
                    search_entry_->grab_focus();
                    return true;
                })));
    window_.add_controller(controller);
}

bool MainWindow::Impl::is_sidebar_collapsed() const
{
    return adw_overlay_split_view_get_collapsed(split_view_) != FALSE;
}

void MainWindow::Impl::sync_sidebar_visibility()
{
    // A collapsed sidebar overlays the torrent list, so it only appears on request.
    auto const show = !is_sidebar_collapsed() && gtr_pref_flag_get(TR_KEY_show_filterbar);
    if ((adw_overlay_split_view_get_show_sidebar(split_view_) != FALSE) != show)
    {
        adw_overlay_split_view_set_show_sidebar(split_view_, show ? TRUE : FALSE);
    }
}

void MainWindow::Impl::on_sidebar_visibility_changed()
{
    if (is_sidebar_collapsed())
    {
        return;
    }

    if (auto const shown = adw_overlay_split_view_get_show_sidebar(split_view_) != FALSE;
        shown != gtr_pref_flag_get(TR_KEY_show_filterbar))
    {
        core_->set_pref(TR_KEY_show_filterbar, shown);
        gtr_action_set_toggled("show-filterbar", shown);
    }
}

void MainWindow::Impl::init_sidebar()
{
    auto* const split_view_object = G_OBJECT(split_view_);

    g_signal_connect_swapped(
        split_view_object,
        "notify::collapsed",
        G_CALLBACK(+[](Impl* impl) { impl->sync_sidebar_visibility(); }),
        this);
    g_signal_connect_swapped(
        split_view_object,
        "notify::show-sidebar",
        G_CALLBACK(+[](Impl* impl) { impl->on_sidebar_visibility_changed(); }),
        this);

    filter_->signal_activated().connect(
        [this]()
        {
            if (is_sidebar_collapsed())
            {
                adw_overlay_split_view_set_show_sidebar(split_view_, FALSE);
            }
        });

    sync_sidebar_visibility();
}

void MainWindow::Impl::init_menus(Glib::RefPtr<Gtk::Builder> const& builder)
{
    gtr_get_widget<Gtk::MenuButton>(builder, "primary_menu_button")
        ->set_menu_model(gtr_action_get_object<Gio::MenuModel>("primary-menu"));

    // The context menu acts on the clicked torrents; these buttons also offer changing the selection.
    auto const torrent_menu = Gio::Menu::create();
    torrent_menu->append_section(gtr_action_get_object<Gio::MenuModel>("torrent-menu"));
    torrent_menu->append_section(gtr_action_get_object<Gio::MenuModel>("selection-menu"));
    gtr_get_widget<Gtk::MenuButton>(builder, "header_torrent_menu_button")->set_menu_model(torrent_menu);
    gtr_get_widget<Gtk::MenuButton>(builder, "selection_torrent_menu_button")->set_menu_model(torrent_menu);

    auto* const add_button = ADW_SPLIT_BUTTON(gtr_get_widget<Gtk::Widget>(builder, "add_button")->gobj());
    adw_split_button_set_menu_model(add_button, gtr_action_get_object<Gio::MenuModel>("add-menu")->gobj());

    /* speed and ratio limits */
    auto* gear_button = gtr_get_widget<Gtk::MenuButton>(builder, "gear_button");
    gear_button->set_menu_model(createOptionsMenu());
    if (auto* const popover = gear_button->get_popover(); popover != nullptr)
    {
        popover->signal_show().connect([this]() { onOptionsClicked(); }, false);
    }

    /* statistics shown in the status bar */
    gtr_get_widget<Gtk::MenuButton>(builder, "ratio_button")->set_menu_model(createStatsMenu());

    gtr_get_widget<Gtk::Button>(builder, "reset_filters_button")
        ->signal_clicked()
        .connect(
            [this]()
            {
                search_bar_->set_search_mode(false);
                filter_->reset();
            });
}

void MainWindow::Impl::prefsChanged(tr_quark const key)
{
    switch (key)
    {
    case TR_KEY_compact_view:
        view_->set_factory(gtr_pref_flag_get(key) ? item_factory_compact_ : item_factory_full_);
        break;

    case TR_KEY_show_statusbar:
        status_->set_visible(gtr_pref_flag_get(key));
        break;

    case TR_KEY_show_filterbar:
        sync_sidebar_visibility();
        break;

    case TR_KEY_show_toolbar:
        toolbar_->set_visible(gtr_pref_flag_get(key));
        break;

    case TR_KEY_statusbar_stats:
        refresh();
        break;

    case TR_KEY_alt_speed_enabled:
    case TR_KEY_alt_speed_up:
    case TR_KEY_alt_speed_down:
        syncAltSpeedButton();
        break;

    default:
        break;
    }
}

MainWindow::Impl::~Impl()
{
    pref_handler_id_.disconnect();
    g_signal_handlers_disconnect_by_data(split_view_, this);
}

void MainWindow::Impl::syncAltSpeedButton()
{
    bool const b = gtr_pref_flag_get(TR_KEY_alt_speed_enabled);
    alt_speed_button_->set_tooltip_text(
        fmt::format(
            fmt::runtime(
                b ? _("Click to disable Alternative Speed Limits\n({download_speed} down, {upload_speed} up)") :
                    _("Click to enable Alternative Speed Limits\n({download_speed} down, {upload_speed} up)")),
            fmt::arg(
                "download_speed",
                Speed{ gtr_pref_int_get<size_t>(TR_KEY_alt_speed_down), Speed::Units::KByps }.to_string()),
            fmt::arg("upload_speed", Speed{ gtr_pref_int_get<size_t>(TR_KEY_alt_speed_up), Speed::Units::KByps }.to_string())));
}

void MainWindow::Impl::onAltSpeedToggledIdle()
{
    core_->set_pref(TR_KEY_alt_speed_enabled, tr_sessionUsesAltSpeed(core_->get_session()));
}

/***
****  Speed limit menu
***/

void MainWindow::Impl::onSpeedToggled(std::string const& action_name, tr_direction dir, bool enabled)
{
    options_actions_->change_action_state(action_name, VariantInt::create(enabled ? 1 : 0));
    core_->set_pref(dir == tr_direction::Up ? TR_KEY_speed_limit_up_enabled : TR_KEY_speed_limit_down_enabled, enabled);
}

void MainWindow::Impl::onSpeedSet(tr_direction dir, int KBps)
{
    core_->set_pref(dir == tr_direction::Up ? TR_KEY_speed_limit_up : TR_KEY_speed_limit_down, KBps);
    core_->set_pref(dir == tr_direction::Up ? TR_KEY_speed_limit_up_enabled : TR_KEY_speed_limit_down_enabled, true);
}

Glib::RefPtr<Gio::MenuModel> MainWindow::Impl::createSpeedMenu(
    Glib::RefPtr<Gio::SimpleActionGroup> const& actions,
    tr_direction dir)
{
    auto& info = speed_menu_info_.at(static_cast<uint8_t>(dir));

    auto m = Gio::Menu::create();

    auto const action_name = fmt::format("speed-limit-{}", dir == tr_direction::Up ? "up" : "down");
    auto const full_action_name = fmt::format("{}.{}", OptionsMenuActionGroupName, action_name);
    info.action = actions->add_action_radio_integer(
        action_name,
        [this, action_name, dir](int value) { onSpeedToggled(action_name, dir, value != 0); },
        0);

    info.section = Gio::Menu::create();

    auto speedlimit_off_item = Gio::MenuItem::create(_("Unlimited"), full_action_name);
    speedlimit_off_item->set_action_and_target(full_action_name, VariantInt::create(0));
    info.section->append_item(speedlimit_off_item);

    info.on_item = Gio::MenuItem::create("...", full_action_name);
    info.on_item->set_action_and_target(full_action_name, VariantInt::create(1));
    info.section->append_item(info.on_item);

    m->append_section(info.section);
    auto section = Gio::Menu::create();

    auto const stock_action_name = fmt::format("{}-stock", action_name);
    auto const full_stock_action_name = fmt::format("{}.{}", OptionsMenuActionGroupName, stock_action_name);
    actions->add_action_with_parameter(
        stock_action_name,
        VariantInt::variant_type(),
        [this, dir](Glib::VariantBase const& value)
        { onSpeedSet(dir, Glib::VariantBase::cast_dynamic<VariantInt>(value).get()); });

    for (auto const KBps : { 50, 100, 250, 500, 1000, 2500, 5000, 10000 })
    {
        auto item = Gio::MenuItem::create(Speed{ KBps, Speed::Units::KByps }.to_string(), full_stock_action_name);
        item->set_action_and_target(full_stock_action_name, VariantInt::create(KBps));
        section->append_item(item);
    }

    m->append_section(section);
    return m;
}

/***
****  Speed limit menu
***/

void MainWindow::Impl::onRatioToggled(std::string const& action_name, bool enabled)
{
    options_actions_->change_action_state(action_name, VariantInt::create(enabled ? 1 : 0));
    core_->set_pref(TR_KEY_seed_ratio_limited, enabled);
}

void MainWindow::Impl::onRatioSet(double ratio)
{
    core_->set_pref(TR_KEY_seed_ratio_limit, ratio);
    core_->set_pref(TR_KEY_seed_ratio_limited, true);
}

Glib::RefPtr<Gio::MenuModel> MainWindow::Impl::createRatioMenu(Glib::RefPtr<Gio::SimpleActionGroup> const& actions)
{
    static auto const stockRatios = std::array<double, 7>({ 0.25, 0.5, 0.75, 1, 1.5, 2, 3 });

    auto& info = ratio_menu_info_;

    auto m = Gio::Menu::create();

    auto const action_name = "ratio-limit"s;
    auto const full_action_name = fmt::format("{}.{}", OptionsMenuActionGroupName, action_name);
    info.action = actions->add_action_radio_integer(
        action_name,
        [this, action_name](int value) { onRatioToggled(action_name, value != 0); },
        0);

    info.section = Gio::Menu::create();

    auto ratio_off_item = Gio::MenuItem::create(_("Seed Forever"), full_action_name);
    ratio_off_item->set_action_and_target(full_action_name, VariantInt::create(0));
    info.section->append_item(ratio_off_item);

    info.on_item = Gio::MenuItem::create("...", full_action_name);
    info.on_item->set_action_and_target(full_action_name, VariantInt::create(1));
    info.section->append_item(info.on_item);

    m->append_section(info.section);
    auto section = Gio::Menu::create();

    auto const stock_action_name = fmt::format("{}-stock", action_name);
    auto const full_stock_action_name = fmt::format("{}.{}", OptionsMenuActionGroupName, stock_action_name);
    actions->add_action_with_parameter(
        stock_action_name,
        VariantDouble::variant_type(),
        [this](Glib::VariantBase const& value) { onRatioSet(Glib::VariantBase::cast_dynamic<VariantDouble>(value).get()); });

    for (auto const ratio : stockRatios)
    {
        auto item = Gio::MenuItem::create(tr_strlratio(ratio), full_stock_action_name);
        item->set_action_and_target(full_stock_action_name, VariantDouble::create(ratio));
        section->append_item(item);
    }

    m->append_section(section);
    return m;
}

/***
****  Option menu
***/

Glib::RefPtr<Gio::MenuModel> MainWindow::Impl::createOptionsMenu()
{
    auto top = Gio::Menu::create();
    auto actions = Gio::SimpleActionGroup::create();

    auto section = Gio::Menu::create();
    section->append_submenu(_("Limit Download Speed"), createSpeedMenu(actions, tr_direction::Down));
    section->append_submenu(_("Limit Upload Speed"), createSpeedMenu(actions, tr_direction::Up));
    top->append_section(section);

    section = Gio::Menu::create();
    section->append_submenu(_("Stop Seeding at Ratio"), createRatioMenu(actions));
    top->append_section(section);

    window_.insert_action_group(std::string(OptionsMenuActionGroupName), actions);
    options_actions_ = actions;

    return top;
}

void MainWindow::Impl::onOptionsClicked()
{
    static auto const update_menu = [](OptionMenuInfo& info, Glib::ustring const& new_on_label, tr_quark on_off_key)
    {
        if (auto on_label = Glib::VariantBase::cast_dynamic<VariantString>(info.on_item->get_attribute_value("label")).get();
            on_label != new_on_label)
        {
            info.on_item->set_label(new_on_label);

            // Items aren't refed by menu on insert but their attributes copied instead, so need to replace.
            // (see https://docs.gtk.org/gio/method.Menu.insert_item.html)
            info.section->remove(info.section->get_n_items() - 1);
            info.section->append_item(info.on_item);
        }

        info.action->change_state(gtr_pref_flag_get(on_off_key) ? 1 : 0);
    };

    update_menu(
        speed_menu_info_[static_cast<uint8_t>(tr_direction::Down)],
        Speed{ gtr_pref_int_get<size_t>(TR_KEY_speed_limit_down), Speed::Units::KByps }.to_string(),
        TR_KEY_speed_limit_down_enabled);

    update_menu(
        speed_menu_info_[static_cast<uint8_t>(tr_direction::Up)],
        Speed{ gtr_pref_int_get<size_t>(TR_KEY_speed_limit_up), Speed::Units::KByps }.to_string(),
        TR_KEY_speed_limit_up_enabled);

    update_menu(
        ratio_menu_info_,
        fmt::format(
            fmt::runtime(_("Stop at Seed Ratio ({ratio})")),
            fmt::arg("ratio", tr_strlratio(gtr_pref_double_get(TR_KEY_seed_ratio_limit)))),
        TR_KEY_seed_ratio_limited);
}

Glib::RefPtr<Gio::MenuModel> MainWindow::Impl::createStatsMenu()
{
    using StatsType = gint32;
    using StatsVariant = Glib::Variant<StatsType>;

    auto const to_var = [](auto const mode)
    {
        return StatsVariant::create(static_cast<StatsType>(mode));
    };

    // build the action group
    static auto constexpr Key = TR_KEY_statusbar_stats;
    auto const action_name = "stats-mode"s;
    auto const current_value = gtr_pref_get<StatsMode>(Key, DefaultStatsMode);
    auto actions = Gio::SimpleActionGroup::create();
    actions->add_action_radio_integer(
        action_name,
        [this, action_name, actions, to_var](gint32 const ival)
        {
            actions->change_action_state(action_name, to_var(ival));
            core_->set_pref(Key, static_cast<StatsMode>(ival));
        },
        static_cast<StatsType>(current_value));

    // build the menu
    auto const full_action_name = fmt::format("{}.{}", StatsMenuActionGroupName, action_name);
    auto top = Gio::Menu::create();
    auto const stats_modes = std::array<std::pair<StatsMode, char const*>, StatsModeCount>({ {
        { StatsMode::TotalRatio, N_("Total Ratio") },
        { StatsMode::SessionRatio, N_("Session Ratio") },
        { StatsMode::TotalTransfer, N_("Total Transfer") },
        { StatsMode::SessionTransfer, N_("Session Transfer") },
    } });
    for (auto const& [mode, display_name] : stats_modes)
    {
        auto item = Gio::MenuItem::create(_(display_name), full_action_name);
        item->set_action_and_target(full_action_name, to_var(mode));
        top->append_item(item);
    }

    window_.insert_action_group(std::string(StatsMenuActionGroupName), actions);

    return top;
}

/***
****  PUBLIC
***/

std::unique_ptr<MainWindow> MainWindow::create(
    Gtk::Application& app,
    Glib::RefPtr<Gio::ActionGroup> const& actions,
    Glib::RefPtr<Session> const& core)
{
    auto const builder = Gtk::Builder::create_from_resource(gtr_get_full_resource_path("MainWindow.ui"));
    return std::unique_ptr<MainWindow>(gtr_get_widget_derived<MainWindow>(builder, "MainWindow", app, actions, core));
}

MainWindow::MainWindow(
    BaseObjectType* cast_item,
    Glib::RefPtr<Gtk::Builder> const& builder,
    Gtk::Application& app,
    Glib::RefPtr<Gio::ActionGroup> const& actions,
    Glib::RefPtr<Session> const& core)
    : Gtk::ApplicationWindow(cast_item)
    , impl_(std::make_unique<Impl>(*this, builder, actions, core))
{
    app.add_window(*this);
}

MainWindow::~MainWindow() = default;

MainWindow::Impl::Impl(
    MainWindow& window,
    Glib::RefPtr<Gtk::Builder> const& builder,
    Glib::RefPtr<Gio::ActionGroup> const& actions,
    Glib::RefPtr<Session> const& core)
    : window_(window)
    , core_(core)
    , split_view_(ADW_OVERLAY_SPLIT_VIEW(gtr_get_widget<Gtk::Widget>(builder, "split_view")->gobj()))
    , window_title_(ADW_WINDOW_TITLE(gtr_get_widget<Gtk::Widget>(builder, "window_title")->gobj()))
    , toast_overlay_(ADW_TOAST_OVERLAY(gtr_get_widget<Gtk::Widget>(builder, "toast_overlay")->gobj()))
    , view_(gtr_get_widget<Gtk::ListView>(builder, "torrents_view"))
    , main_stack_(gtr_get_widget<Gtk::Stack>(builder, "main_stack"))
    , search_bar_(gtr_get_widget<Gtk::SearchBar>(builder, "search_bar"))
    , search_entry_(gtr_get_widget<Gtk::SearchEntry>(builder, "search_entry"))
    , selection_bar_(gtr_get_widget<Gtk::ActionBar>(builder, "selection_bar"))
    , toolbar_(gtr_get_widget<Gtk::Widget>(builder, "toolbar"))
    , filter_(gtr_get_widget_derived<FilterBar>(builder, "filterbar", core_))
    , status_(gtr_get_widget<Gtk::Widget>(builder, "statusbar"))
    , ul_lb_(gtr_get_widget<Gtk::Label>(builder, "upload_speed_label"))
    , dl_lb_(gtr_get_widget<Gtk::Label>(builder, "download_speed_label"))
    , stats_lb_(gtr_get_widget<Gtk::Label>(builder, "stats_label"))
    , alt_speed_button_(gtr_get_widget<Gtk::ToggleButton>(builder, "alt_speed_button"))
{
    window.set_title(Glib::get_application_name());
    window.set_default_size(gtr_pref_int_get<int>(TR_KEY_main_window_width), gtr_pref_int_get<int>(TR_KEY_main_window_height));

    if (gtr_pref_flag_get(TR_KEY_main_window_is_maximized))
    {
        window.maximize();
    }

    window.insert_action_group("win", actions);

    init_menus(builder);
    init_view(filter_->get_filter_model());
    init_search();
    init_sidebar();

    /* listen for prefs changes that affect the window */
    prefsChanged(TR_KEY_compact_view);
    prefsChanged(TR_KEY_show_statusbar);
    prefsChanged(TR_KEY_statusbar_stats);
    prefsChanged(TR_KEY_show_toolbar);
    prefsChanged(TR_KEY_alt_speed_enabled);
    pref_handler_id_ = core_->signal_prefs_changed().connect(sigc::mem_fun(*this, &Impl::prefsChanged));

    tr_sessionSetAltSpeedFunc(
        core_->get_session(),
        [this](bool const /*is_enabled*/, bool const /*by_user*/)
        { Glib::signal_idle().connect_once([this]() { onAltSpeedToggledIdle(); }); });

    update_view_state();
    refresh();
}

void MainWindow::Impl::updateStats()
{
    static_assert(StatsModeCount == 4U, "StatsMode changed: update this code");
    auto const mode = gtr_pref_get<StatsMode>(TR_KEY_statusbar_stats, DefaultStatsMode);
    auto const use_session_stats = mode == StatsMode::SessionRatio || mode == StatsMode::SessionTransfer;
    auto const* const ses = core_->get_session();
    auto const stats = use_session_stats ? tr_sessionGetStats(ses) : tr_sessionGetCumulativeStats(ses);
    gtr_label_set_text(
        *stats_lb_,
        mode == StatsMode::SessionTransfer || mode == StatsMode::TotalTransfer ?
            fmt::format(
                fmt::runtime(_("Down: {downloaded_size}, Up: {uploaded_size}")),
                fmt::arg("downloaded_size", tr_strlsize(stats.downloadedBytes)),
                fmt::arg("uploaded_size", tr_strlsize(stats.uploadedBytes))) :
            fmt::format(fmt::runtime(_("Ratio: {ratio}")), fmt::arg("ratio", tr_strlratio(stats.ratio))));
}

void MainWindow::Impl::updateSpeeds()
{
    if (core_->get_session() == nullptr)
    {
        return;
    }

    auto dn_speed = Speed{};
    auto up_speed = Speed{};

    auto const model = core_->get_model();
    for (auto i = 0U, count = model->get_n_items(); i < count; ++i)
    {
        auto const torrent = gtr_ptr_dynamic_cast<Torrent>(model->get_object(i));
        dn_speed += torrent->get_speed_down();
        up_speed += torrent->get_speed_up();
    }

    gtr_label_set_text(*dl_lb_, dn_speed.to_string());
    gtr_label_set_text(*ul_lb_, up_speed.to_string());
}

void MainWindow::refresh()
{
    impl_->refresh();
}

void MainWindow::Impl::refresh()
{
    if (core_ != nullptr && core_->get_session() != nullptr)
    {
        updateSpeeds();
        updateStats();
    }
}

void MainWindow::show_toast(Glib::ustring const& title)
{
    impl_->show_toast(title);
}

void MainWindow::Impl::show_toast(Glib::ustring const& title)
{
    adw_toast_overlay_add_toast(toast_overlay_, adw_toast_new(title.c_str()));
}

void MainWindow::show_closing_page(std::function<void()> const& on_quit_now)
{
    impl_->show_closing_page(on_quit_now);
}

void MainWindow::Impl::show_closing_page(std::function<void()> const& on_quit_now)
{
    auto* const page = adw_status_page_new();
    adw_status_page_set_title(ADW_STATUS_PAGE(page), _("Closing Connections…"));
    adw_status_page_set_description(ADW_STATUS_PAGE(page), _("Sending upload/download totals to tracker…"));
    adw_status_page_set_paintable(ADW_STATUS_PAGE(page), GDK_PAINTABLE(adw_spinner_paintable_new(nullptr)));

    auto* const button = Gtk::make_managed<Gtk::Button>(_("_Quit Now"), true);
    button->set_halign(Gtk::Align::CENTER);
    button->add_css_class("pill");
    button->signal_clicked().connect(on_quit_now);
    adw_status_page_set_child(ADW_STATUS_PAGE(page), GTK_WIDGET(button->gobj()));

    auto* const toolbar_view = adw_toolbar_view_new();
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(toolbar_view), adw_header_bar_new());
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(toolbar_view), page);

    adw_application_window_set_content(ADW_APPLICATION_WINDOW(window_.gobj()), toolbar_view);
    button->grab_focus();
}

void MainWindow::for_each_selected_torrent(std::function<void(Glib::RefPtr<Torrent> const&)> const& callback) const
{
    for_each_selected_torrent_until(sigc::bind_return(callback, false));
}

bool MainWindow::for_each_selected_torrent_until(std::function<bool(Glib::RefPtr<Torrent> const&)> const& callback) const
{
    auto const selection = impl_->get_selection();
    auto const model = selection->get_model();

    auto const selected_items = selection->get_selection(); // TODO(C++20): Move into the `for`
    for (auto const position : *selected_items)
    {
        if (callback(gtr_ptr_dynamic_cast<Torrent>(model->get_object(position))))
        {
            return true;
        }
    }

    return false;
}

void MainWindow::select_all()
{
    impl_->get_selection()->select_all();
}

void MainWindow::unselect_all()
{
    impl_->get_selection()->unselect_all();
}

void MainWindow::set_busy(bool isBusy)
{
    if (get_realized())
    {
        auto const cursor = isBusy ? Gdk::Cursor::create(Glib::ustring("wait")) : Glib::RefPtr<Gdk::Cursor>();
        set_cursor(cursor);
    }
}

sigc::signal<void()>& MainWindow::signal_selection_changed()
{
    return impl_->signal_selection_changed();
}
