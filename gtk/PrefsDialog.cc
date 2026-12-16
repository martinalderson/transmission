// This file Copyright © Mnemosyne LLC.
// It may be used under GPLv2 (SPDX: GPL-2.0-only), GPLv3 (SPDX: GPL-3.0-only),
// or any future license endorsed by Mnemosyne LLC.
// License text can be found in the licenses/ folder.

#include "PrefsDialog.h"

#include "FreeSpaceLabel.h"
#include "PathButton.h"
#include "Prefs.h"
#include "Session.h"
#include "Utils.h"
#include <adwaita.h>

#include <libtransmission/transmission.h>
#include <libtransmission/web-utils.h>

#include <glibmm/date.h>
#include <glibmm/i18n.h>
#include <glibmm/main.h>
#include <glibmm/propertyproxy.h>
#include <glibmm/timer.h>
#include <glibmm/ustring.h>
#include <gtkmm/button.h>
#include <gtkmm/eventcontrollerfocus.h>
#include <gtkmm/textview.h>
#include <gtkmm/widget.h>

#include <fmt/format.h>
#include <fmt/ranges.h>

#include <algorithm>
#include <array>
#include <functional>
#include <limits>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

using namespace tr::Values;

class PrefsDialog::Impl
{
public:
    Impl(Glib::RefPtr<Gtk::Builder> const& builder, Glib::RefPtr<Session> const& core);
    Impl(Impl&&) = delete;
    Impl(Impl const&) = delete;
    Impl& operator=(Impl&&) = delete;
    Impl& operator=(Impl const&) = delete;
    ~Impl();

private:
    enum PortTestStatus : uint8_t
    {
        PORT_TEST_UNKNOWN = 0U,
        PORT_TEST_CHECKING,
        PORT_TEST_OPEN,
        PORT_TEST_CLOSED,
        PORT_TEST_ERROR
    };

    static auto constexpr BlocklistUpdateResultDisplayTimeoutInSeconds = 3U;

    // generic preference rows

    Gtk::Widget* get_widget(char const* name) const;
    void init_toggle(char const* name, tr_quark key);
    void init_entry(char const* name, tr_quark key);
    void init_text_view(char const* name, tr_quark key);
    PathButton* init_chooser_button(char const* name, tr_quark key);
    void init_combo(char const* name, tr_quark key, std::vector<std::pair<Glib::ustring, int>> const& items, int value);
    void init_time_combo(char const* name, tr_quark key);
    void init_week_combo(char const* name, tr_quark key);
    void on_activated(char const* name, std::function<void()> callback);

    template<typename T>
    AdwSpinRow* init_spin_row(char const* name, tr_quark key, T low, T high, T step);

    template<typename T>
    void spun_cb(AdwSpinRow* row, tr_quark key);

    void localize_title(char const* name, Glib::ustring const& speed_units) const;

    // pages

    void init_general_page();
    void init_transfers_page();
    void init_speed_page();
    void init_network_page();
    void init_remote_page();

    // network

    void update_blocklist_text();
    void on_blocklist_updated(bool success);
    void on_blocklist_update();
    void on_blocklist_url_changed();

    void port_test_set_sensitive();
    void update_port_status_text();
    void on_port_tested(std::optional<bool> result, Session::PortTestIpProtocol ip_protocol);
    void on_port_test();
    static std::string_view get_port_status_text(PortTestStatus status) noexcept;

    // remote

    void add_whitelist_row(Glib::ustring const& address);
    void remove_whitelist_row(AdwEntryRow* row);
    void refresh_whitelist();
    void refresh_whitelist_sensitivity();

    void on_core_prefs_changed(tr_quark key);

    static auto get_weekday_string(Glib::Date::Weekday weekday);

private:
    Glib::RefPtr<Gtk::Builder> const builder_;
    Glib::RefPtr<Session> const core_;

    FreeSpaceLabel* freespace_label_ = nullptr;

    Gtk::Button* update_blocklist_button_ = nullptr;
    AdwPreferencesRow* blocklist_stats_row_ = nullptr;
    AdwEntryRow* blocklist_url_row_ = nullptr;

    AdwActionRow* port_status_row_ = nullptr;
    Gtk::Button* port_button_ = nullptr;
    AdwSpinRow* port_spin_ = nullptr;
    std::array<PortTestStatus, Session::NUM_PORT_TEST_IP_PROTOCOL> port_test_status_ = {};

    AdwExpanderRow* whitelist_row_ = nullptr;
    GtkWidget* whitelist_add_row_ = nullptr;
    std::vector<std::pair<AdwEntryRow*, Gtk::Button*>> whitelist_rows_;

    std::map<tr_quark, std::pair<std::unique_ptr<Glib::Timer>, sigc::connection>> spin_timers_;
    std::list<std::function<void()>> activated_callbacks_;
    std::vector<std::pair<GObject*, gulong>> handlers_;
    std::vector<sigc::connection> connections_;
};

namespace
{

template<typename T>
Glib::PropertyProxy<T> property(Gtk::Widget* widget, char const* name)
{
    return Glib::PropertyProxy<T>(widget, name);
}

} // namespace

/**
***  Generic preference rows
**/

Gtk::Widget* PrefsDialog::Impl::get_widget(char const* name) const
{
    return gtr_get_widget<Gtk::Widget>(builder_, name);
}

// Binds a boolean preference to a switch row or to an expander row's enable switch.
void PrefsDialog::Impl::init_toggle(char const* name, tr_quark const key)
{
    auto* const widget = get_widget(name);
    auto const is_expander = ADW_IS_EXPANDER_ROW(widget->gobj());
    auto proxy = property<bool>(widget, is_expander ? "enable-expansion" : "active");

    proxy.set_value(gtr_pref_flag_get(key));

    // Show the settings that an enabled option governs.
    if (is_expander)
    {
        adw_expander_row_set_expanded(ADW_EXPANDER_ROW(widget->gobj()), gtr_pref_flag_get(key) ? TRUE : FALSE);
    }

    connections_.push_back(proxy.signal_changed().connect(
        [this, widget, key, is_expander]()
        { core_->set_pref(key, property<bool>(widget, is_expander ? "enable-expansion" : "active").get_value()); }));
}

void PrefsDialog::Impl::init_entry(char const* name, tr_quark const key)
{
    auto* const widget = get_widget(name);
    gtk_editable_set_text(GTK_EDITABLE(widget->gobj()), gtr_pref_string_get(key).c_str());
    connections_.push_back(
        property<Glib::ustring>(widget, "text")
            .signal_changed()
            .connect([this, widget, key]()
                     { core_->set_pref(key, std::string(gtk_editable_get_text(GTK_EDITABLE(widget->gobj())))); }));
}

void PrefsDialog::Impl::init_text_view(char const* name, tr_quark const key)
{
    auto* const view = gtr_get_widget<Gtk::TextView>(builder_, name);

    auto buffer = view->get_buffer();
    buffer->set_text(gtr_pref_string_get(key));

    auto focus_controller = Gtk::EventControllerFocus::create();
    connections_.push_back(
        focus_controller->signal_leave().connect([this, buffer, key]() { core_->set_pref(key, buffer->get_text()); }));
    view->add_controller(focus_controller);
}

PathButton* PrefsDialog::Impl::init_chooser_button(char const* name, tr_quark const key)
{
    auto* const button = gtr_get_widget_derived<PathButton>(builder_, name);

    if (auto const path = gtr_pref_string_get(key); !path.empty())
    {
        button->set_filename(path);
    }

    connections_.push_back(
        button->signal_selection_changed().connect([this, button, key]() { core_->set_pref(key, button->get_filename()); }));
    return button;
}

void PrefsDialog::Impl::init_combo(
    char const* name,
    tr_quark const key,
    std::vector<std::pair<Glib::ustring, int>> const& items,
    int const value)
{
    auto* const widget = get_widget(name);
    auto* const row = ADW_COMBO_ROW(widget->gobj());
    gtr_combo_row_set_enum(row, items);
    gtr_combo_row_set_active_enum(row, value);
    connections_.push_back(
        property<guint>(widget, "selected")
            .signal_changed()
            .connect([this, row, key]() { core_->set_pref(key, gtr_combo_row_get_active_enum(row)); }));
}

void PrefsDialog::Impl::init_time_combo(char const* name, tr_quark const key)
{
    static auto constexpr StepMinutes = 15;

    auto items = std::vector<std::pair<Glib::ustring, int>>{};
    for (int i = 0; i < 60 * 24; i += StepMinutes)
    {
        items.emplace_back(fmt::format("{:02}:{:02}", i / 60, i % 60), i);
    }

    init_combo(name, key, items, gtr_pref_int_get<int>(key) / StepMinutes * StepMinutes);
}

auto PrefsDialog::Impl::get_weekday_string(Glib::Date::Weekday weekday)
{
    auto date = Glib::Date{};
    date.set_time_current();
    date.add_days(static_cast<int>(weekday) - static_cast<int>(date.get_weekday()));
    return date.format_string("%A");
}

void PrefsDialog::Impl::init_week_combo(char const* name, tr_quark const key)
{
    init_combo(
        name,
        key,
        {
            { _("Every Day"), TR_SCHED_ALL },
            { _("Weekdays"), TR_SCHED_WEEKDAY },
            { _("Weekends"), TR_SCHED_WEEKEND },
            { get_weekday_string(Glib::Date::Weekday::MONDAY), TR_SCHED_MON },
            { get_weekday_string(Glib::Date::Weekday::TUESDAY), TR_SCHED_TUES },
            { get_weekday_string(Glib::Date::Weekday::WEDNESDAY), TR_SCHED_WED },
            { get_weekday_string(Glib::Date::Weekday::THURSDAY), TR_SCHED_THURS },
            { get_weekday_string(Glib::Date::Weekday::FRIDAY), TR_SCHED_FRI },
            { get_weekday_string(Glib::Date::Weekday::SATURDAY), TR_SCHED_SAT },
            { get_weekday_string(Glib::Date::Weekday::SUNDAY), TR_SCHED_SUN },
        },
        gtr_pref_int_get<int>(key));
}

// Connects to an AdwButtonRow's "activated" signal, which gtkmm can't wrap.
void PrefsDialog::Impl::on_activated(char const* name, std::function<void()> callback)
{
    auto* const object = gtr_get_gobject(builder_, name);
    auto& stored = activated_callbacks_.emplace_back(std::move(callback));
    handlers_.emplace_back(
        object,
        g_signal_connect_swapped(object, "activated", G_CALLBACK(+[](std::function<void()> const* cb) { (*cb)(); }), &stored));
}

template<typename T>
AdwSpinRow* PrefsDialog::Impl::init_spin_row(char const* name, tr_quark const key, T const low, T const high, T const step)
{
    auto* const widget = get_widget(name);
    auto* const row = ADW_SPIN_ROW(widget->gobj());
    adw_spin_row_set_adjustment(
        row,
        gtk_adjustment_new(
            static_cast<double>(gtr_pref_get<T>(key)),
            static_cast<double>(low),
            static_cast<double>(high),
            static_cast<double>(step),
            static_cast<double>(step) * 10,
            0));
    adw_spin_row_set_digits(row, std::is_floating_point_v<T> ? 2 : 0);
    connections_.push_back(
        property<double>(widget, "value").signal_changed().connect([this, row, key]() { spun_cb<T>(row, key); }));
    return row;
}

// The user may spin through many values, so wait until they pause before pushing one to the core.
template<typename T>
void PrefsDialog::Impl::spun_cb(AdwSpinRow* row, tr_quark const key)
{
    static constexpr auto SpinIdleThresholdSec = 0.33;

    auto last_change_it = spin_timers_.find(key);
    if (last_change_it == spin_timers_.end())
    {
        auto timeout_tag = Glib::signal_timeout().connect_seconds(
            [this, row, key]()
            {
                auto const it = spin_timers_.find(key);
                g_return_val_if_fail(it != spin_timers_.end(), false);

                if (it->second.first->elapsed() < SpinIdleThresholdSec)
                {
                    return true;
                }

                core_->set_pref(key, static_cast<T>(adw_spin_row_get_value(row)));
                spin_timers_.erase(it);
                return false;
            },
            1);
        last_change_it = spin_timers_.emplace(key, std::pair(std::make_unique<Glib::Timer>(), timeout_tag)).first;
    }

    last_change_it->second.first->start();
}

void PrefsDialog::Impl::localize_title(char const* name, Glib::ustring const& speed_units) const
{
    auto* const row = ADW_PREFERENCES_ROW(gtr_get_gobject(builder_, name));
    auto const title = fmt::format(fmt::runtime(adw_preferences_row_get_title(row)), fmt::arg("speed_units", speed_units));
    adw_preferences_row_set_title(row, title.c_str());
}

/**
***  General
**/

void PrefsDialog::Impl::init_general_page()
{
    init_toggle("watch_dir_check", TR_KEY_watch_dir_enabled);
    init_chooser_button("watch_dir_chooser", TR_KEY_watch_dir);
    init_toggle("show_options_dialog_check", TR_KEY_show_options_window);
    init_toggle("start_on_add_check", TR_KEY_start_added_torrents);
    init_toggle("trash_on_add_check", TR_KEY_trash_original_torrent_files);

    init_toggle("inhibit_hibernation_check", TR_KEY_inhibit_desktop_hibernation);

    init_toggle("notify_on_torrent_add_check", TR_KEY_torrent_added_notification_enabled);
    init_toggle("notify_on_torrent_finish_check", TR_KEY_torrent_complete_notification_enabled);
    init_toggle("ding_no_torrent_finish_check", TR_KEY_torrent_complete_sound_enabled);

    on_activated("help_button", []() { gtr_open_uri(gtr_get_help_uri() + "/html/preferences.html"); });
}

/**
***  Transfers
**/

void PrefsDialog::Impl::init_transfers_page()
{
    init_chooser_button("download_dir_chooser", TR_KEY_download_dir);
    freespace_label_ = gtr_get_widget_derived<FreeSpaceLabel>(builder_, "download_dir_stats_label", core_);

    init_spin_row<uint16_t>(
        "max_active_downloads_spin",
        TR_KEY_download_queue_size,
        0,
        std::numeric_limits<uint16_t>::max(),
        1);
    init_spin_row<uint16_t>(
        "max_inactive_time_spin",
        TR_KEY_queue_stalled_minutes,
        1,
        std::numeric_limits<uint16_t>::max(),
        15);

    init_toggle("append_suffix_to_incomplete_check", TR_KEY_rename_partial_files);
    init_toggle("incomplete_dir_check", TR_KEY_incomplete_dir_enabled);
    init_chooser_button("incomplete_dir_chooser", TR_KEY_incomplete_dir);
    init_toggle("download_done_script_check", TR_KEY_script_torrent_done_enabled);
    init_chooser_button("download_done_script_chooser", TR_KEY_script_torrent_done_filename);

    init_toggle("stop_seeding_ratio_check", TR_KEY_seed_ratio_limited);
    init_spin_row<double>("stop_seeding_ratio_spin", TR_KEY_seed_ratio_limit, 0, 1000, 0.05);
    init_toggle("stop_seeding_timeout_check", TR_KEY_idle_seeding_limit_enabled);
    init_spin_row<uint16_t>("stop_seeding_timeout_spin", TR_KEY_idle_seeding_limit, 1, 40320, 5);
    init_toggle("seeding_done_script_check", TR_KEY_script_torrent_done_seeding_enabled);
    init_chooser_button("seeding_done_script_chooser", TR_KEY_script_torrent_done_seeding_filename);

    on_core_prefs_changed(TR_KEY_download_dir);
}

/**
***  Speed
**/

void PrefsDialog::Impl::init_speed_page()
{
    auto const speed_units = Glib::ustring(std::string(Speed::units().display_name(Speed::Units::KByps)));
    static auto constexpr MaxSpeed = std::numeric_limits<uint32_t>::max();

    init_toggle("upload_limit_check", TR_KEY_speed_limit_up_enabled);
    localize_title("upload_limit_spin", speed_units);
    init_spin_row<uint32_t>("upload_limit_spin", TR_KEY_speed_limit_up, 0, MaxSpeed, 5);

    init_toggle("download_limit_check", TR_KEY_speed_limit_down_enabled);
    localize_title("download_limit_spin", speed_units);
    init_spin_row<uint32_t>("download_limit_spin", TR_KEY_speed_limit_down, 0, MaxSpeed, 5);

    localize_title("alt_upload_limit_spin", speed_units);
    init_spin_row<uint32_t>("alt_upload_limit_spin", TR_KEY_alt_speed_up, 0, MaxSpeed, 5);
    localize_title("alt_download_limit_spin", speed_units);
    init_spin_row<uint32_t>("alt_download_limit_spin", TR_KEY_alt_speed_down, 0, MaxSpeed, 5);

    init_toggle("alt_schedule_time_check", TR_KEY_alt_speed_time_enabled);
    init_time_combo("alt_speed_start_time_combo", TR_KEY_alt_speed_time_begin);
    init_time_combo("alt_speed_end_time_combo", TR_KEY_alt_speed_time_end);
    init_week_combo("alt_speed_days_combo", TR_KEY_alt_speed_time_day);
}

/**
***  Network
**/

void PrefsDialog::Impl::update_blocklist_text()
{
    auto const n = tr_blocklistGetRuleCount(core_->get_session());
    auto const msg = fmt::format(
        fmt::runtime(ngettext("Blocklist has {count:L} entry", "Blocklist has {count:L} entries", n)),
        fmt::arg("count", n));
    adw_preferences_row_set_title(blocklist_stats_row_, msg.c_str());
}

void PrefsDialog::Impl::on_blocklist_updated(bool success)
{
    update_blocklist_button_->set_sensitive(true);
    adw_preferences_row_set_title(blocklist_stats_row_, success ? _("Blocklist updated!") : _("Couldn't update blocklist"));

    connections_.push_back(
        Glib::signal_timeout().connect_seconds(
            sigc::bind_return(sigc::mem_fun(*this, &Impl::update_blocklist_text), false),
            BlocklistUpdateResultDisplayTimeoutInSeconds));
}

void PrefsDialog::Impl::on_blocklist_update()
{
    update_blocklist_button_->set_sensitive(false);
    adw_preferences_row_set_title(blocklist_stats_row_, _("Getting new blocklist…"));
    core_->blocklist_update();
}

void PrefsDialog::Impl::on_blocklist_url_changed()
{
    update_blocklist_button_->set_sensitive(tr_urlIsValid(gtk_editable_get_text(GTK_EDITABLE(blocklist_url_row_))));
}

std::string_view PrefsDialog::Impl::get_port_status_text(PortTestStatus const status) noexcept
{
    switch (status)
    {
    case PORT_TEST_UNKNOWN:
        return C_("Port test status", "unknown");
    case PORT_TEST_CHECKING:
        return C_("Port test status", "checking…");
    case PORT_TEST_OPEN:
        return C_("Port test status", "open");
    case PORT_TEST_CLOSED:
        return C_("Port test status", "closed");
    case PORT_TEST_ERROR:
        return C_("Port test status", "error");
    default:
        return {};
    }
}

void PrefsDialog::Impl::update_port_status_text()
{
    auto const status_ipv4 = get_port_status_text(port_test_status_[Session::PORT_TEST_IPV4]);
    auto const status_ipv6 = get_port_status_text(port_test_status_[Session::PORT_TEST_IPV6]);

    auto const text = port_test_status_[Session::PORT_TEST_IPV4] == port_test_status_[Session::PORT_TEST_IPV6] ?
        std::string(status_ipv4) :
        fmt::format(
            fmt::runtime(_("{status_ipv4} (IPv4), {status_ipv6} (IPv6)")),
            fmt::arg("status_ipv4", status_ipv4),
            fmt::arg("status_ipv6", status_ipv6));
    adw_action_row_set_subtitle(port_status_row_, text.c_str());
}

// Follows the RPC calls rather than the displayed status, so the controls stay
// disabled while tests of a since-changed port are still in flight.
void PrefsDialog::Impl::port_test_set_sensitive()
{
    auto const sensitive = !core_->port_test_pending(Session::PORT_TEST_IPV4) &&
        !core_->port_test_pending(Session::PORT_TEST_IPV6);
    port_button_->set_sensitive(sensitive);
    gtk_widget_set_sensitive(GTK_WIDGET(port_spin_), sensitive ? TRUE : FALSE);
}

void PrefsDialog::Impl::on_port_tested(std::optional<bool> const result, Session::PortTestIpProtocol const ip_protocol)
{
    auto constexpr ResultToStatus = [](std::optional<bool> const res)
    {
        if (!res)
        {
            return PORT_TEST_ERROR;
        }
        if (!*res)
        {
            return PORT_TEST_CLOSED;
        }
        return PORT_TEST_OPEN;
    };

    // Only results for the port being checked are shown;
    // a result arriving after the port changed is for the old port.
    if (auto& status = port_test_status_[ip_protocol]; status == PORT_TEST_CHECKING)
    {
        status = ResultToStatus(result);
        update_port_status_text();
    }

    port_test_set_sensitive();
}

void PrefsDialog::Impl::on_port_test()
{
    port_test_status_[Session::PORT_TEST_IPV4] = PORT_TEST_CHECKING;
    port_test_status_[Session::PORT_TEST_IPV6] = PORT_TEST_CHECKING;
    update_port_status_text();

    core_->port_test(Session::PORT_TEST_IPV4);
    core_->port_test(Session::PORT_TEST_IPV6);

    port_test_set_sensitive();
}

void PrefsDialog::Impl::init_network_page()
{
    port_status_row_ = ADW_ACTION_ROW(gtr_get_gobject(builder_, "listening_port_status_row"));
    port_button_ = gtr_get_widget<Gtk::Button>(builder_, "test_listening_port_button");
    port_spin_ = init_spin_row<uint16_t>("listening_port_spin", TR_KEY_peer_port, 1, std::numeric_limits<uint16_t>::max(), 1);

    connections_.push_back(port_button_->signal_clicked().connect([this]() { on_port_test(); }));
    connections_.push_back(core_->signal_port_tested().connect(
        [this](std::optional<bool> status, Session::PortTestIpProtocol ip_protocol) { on_port_tested(status, ip_protocol); }));
    update_port_status_text();

    init_toggle("pick_random_listening_port_at_start_check", TR_KEY_peer_port_random_on_start);
    init_toggle("enable_listening_port_forwarding_check", TR_KEY_port_forwarding_enabled);

    init_spin_row<uint16_t>(
        "max_torrent_peers_spin",
        TR_KEY_peer_limit_per_torrent,
        1,
        std::numeric_limits<uint16_t>::max(),
        5);
    init_spin_row<uint16_t>("max_total_peers_spin", TR_KEY_peer_limit_global, 1, std::numeric_limits<uint16_t>::max(), 5);

#ifdef WITH_UTP
    init_toggle("enable_utp_check", TR_KEY_utp_enabled);
#else
    get_widget("enable_utp_check")->set_visible(false);
#endif

    init_toggle("enable_pex_check", TR_KEY_pex_enabled);
    init_toggle("enable_dht_check", TR_KEY_dht_enabled);
    init_toggle("enable_lpd_check", TR_KEY_lpd_enabled);

    init_combo(
        "encryption_mode_combo",
        TR_KEY_encryption,
        {
            { _("Allow encryption"), TR_CLEAR_PREFERRED },
            { _("Prefer encryption"), TR_ENCRYPTION_PREFERRED },
            { _("Require encryption"), TR_ENCRYPTION_REQUIRED },
        },
        static_cast<int>(gtr_pref_get<tr_encryption_mode>(TR_KEY_encryption, TR_ENCRYPTION_PREFERRED)));

    update_blocklist_button_ = gtr_get_widget<Gtk::Button>(builder_, "update_blocklist_button");
    blocklist_stats_row_ = ADW_PREFERENCES_ROW(gtr_get_gobject(builder_, "blocklist_stats_row"));
    blocklist_url_row_ = ADW_ENTRY_ROW(gtr_get_gobject(builder_, "blocklist_url_entry"));

    init_toggle("blocklist_check", TR_KEY_blocklist_enabled);
    init_entry("blocklist_url_entry", TR_KEY_blocklist_url);
    init_toggle("blocklist_autoupdate_check", TR_KEY_blocklist_updates_enabled);

    update_blocklist_text();
    connections_.push_back(update_blocklist_button_->signal_clicked().connect([this]() { on_blocklist_update(); }));
    connections_.push_back(
        property<Glib::ustring>(get_widget("blocklist_url_entry"), "text")
            .signal_changed()
            .connect([this]() { on_blocklist_url_changed(); }));
    on_blocklist_url_changed();
    connections_.push_back(core_->signal_blocklist_updated().connect(sigc::mem_fun(*this, &Impl::on_blocklist_updated)));

    init_text_view("default_trackers_view", TR_KEY_default_trackers);
}

/**
***  Remote
**/

void PrefsDialog::Impl::refresh_whitelist()
{
    auto addresses = std::vector<std::string>{};

    for (auto const& [row, button] : whitelist_rows_)
    {
        if (auto address = gtr_str_strip(std::string_view(gtk_editable_get_text(GTK_EDITABLE(row)))); !address.empty())
        {
            addresses.emplace_back(std::move(address));
        }
    }

    core_->set_pref(TR_KEY_rpc_whitelist, fmt::format("{}", fmt::join(addresses, ",")));
}

// The whitelist must keep at least one address.
void PrefsDialog::Impl::refresh_whitelist_sensitivity()
{
    for (auto const& [row, button] : whitelist_rows_)
    {
        button->set_sensitive(whitelist_rows_.size() > 1);
    }
}

void PrefsDialog::Impl::add_whitelist_row(Glib::ustring const& address)
{
    auto* const row = ADW_ENTRY_ROW(adw_entry_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), _("IP Address"));
    gtk_editable_set_text(GTK_EDITABLE(row), address.c_str());

    auto* const remove_button = Gtk::make_managed<Gtk::Button>();
    remove_button->set_icon_name("user-trash-symbolic");
    remove_button->set_tooltip_text(_("Remove"));
    remove_button->set_valign(Gtk::Align::CENTER);
    remove_button->add_css_class("flat");
    adw_entry_row_add_suffix(row, GTK_WIDGET(remove_button->gobj()));

    connections_.push_back(remove_button->signal_clicked().connect([this, row]() { remove_whitelist_row(row); }));
    connections_.push_back(
        property<Glib::ustring>(Glib::wrap(GTK_WIDGET(row)), "text")
            .signal_changed()
            .connect([this]() { refresh_whitelist(); }));

    // Keep the "Add Address" row last.
    g_object_ref(whitelist_add_row_);
    adw_expander_row_remove(whitelist_row_, whitelist_add_row_);
    adw_expander_row_add_row(whitelist_row_, GTK_WIDGET(row));
    adw_expander_row_add_row(whitelist_row_, whitelist_add_row_);
    g_object_unref(whitelist_add_row_);

    whitelist_rows_.emplace_back(row, remove_button);
    refresh_whitelist_sensitivity();
}

void PrefsDialog::Impl::remove_whitelist_row(AdwEntryRow* row)
{
    auto const it = std::find_if(
        std::begin(whitelist_rows_),
        std::end(whitelist_rows_),
        [row](auto const& item) { return item.first == row; });
    if (it == std::end(whitelist_rows_))
    {
        return;
    }

    whitelist_rows_.erase(it);
    adw_expander_row_remove(whitelist_row_, GTK_WIDGET(row));
    refresh_whitelist();
    refresh_whitelist_sensitivity();
}

void PrefsDialog::Impl::init_remote_page()
{
    init_toggle("enable_rpc_check", TR_KEY_rpc_enabled);
    init_spin_row<uint16_t>("rpc_port_spin", TR_KEY_rpc_port, 0, std::numeric_limits<uint16_t>::max(), 1);

    init_toggle("enable_rpc_auth_check", TR_KEY_rpc_authentication_required);
    init_entry("rpc_username_entry", TR_KEY_rpc_username);
    init_entry("rpc_password_entry", TR_KEY_rpc_password);

    init_toggle("rpc_whitelist_check", TR_KEY_rpc_whitelist_enabled);
    whitelist_row_ = ADW_EXPANDER_ROW(gtr_get_gobject(builder_, "rpc_whitelist_check"));
    whitelist_add_row_ = GTK_WIDGET(gtr_get_gobject(builder_, "add_to_rpc_whitelist_button"));

    auto stream = std::istringstream(gtr_pref_string_get(TR_KEY_rpc_whitelist));
    for (std::string address; std::getline(stream, address, ',');)
    {
        if (address = gtr_str_strip(address); !address.empty())
        {
            add_whitelist_row(address);
        }
    }

    on_activated(
        "add_to_rpc_whitelist_button",
        [this]()
        {
            add_whitelist_row({});
            gtk_widget_grab_focus(GTK_WIDGET(whitelist_rows_.back().first));
        });

    on_activated(
        "open_web_client_button",
        []() { gtr_open_uri(fmt::format("http://localhost:{}/", gtr_pref_int_get<uint16_t>(TR_KEY_rpc_port))); });
}

/**
***
**/

void PrefsDialog::Impl::on_core_prefs_changed(tr_quark const key)
{
    if (key == TR_KEY_download_dir)
    {
        freespace_label_->set_dir(tr_sessionGetDownloadDir(core_->get_session()));
    }
    else if (key == TR_KEY_peer_port)
    {
        port_test_status_[Session::PORT_TEST_IPV4] = PORT_TEST_UNKNOWN;
        port_test_status_[Session::PORT_TEST_IPV6] = PORT_TEST_UNKNOWN;
        update_port_status_text();
        port_test_set_sensitive();
    }
}

PrefsDialog::Impl::Impl(Glib::RefPtr<Gtk::Builder> const& builder, Glib::RefPtr<Session> const& core)
    : builder_(builder)
    , core_(core)
{
    init_general_page();
    init_transfers_page();
    init_speed_page();
    init_network_page();
    init_remote_page();

    connections_.push_back(core_->signal_prefs_changed().connect(sigc::mem_fun(*this, &Impl::on_core_prefs_changed)));
}

PrefsDialog::Impl::~Impl()
{
    for (auto& connection : connections_)
    {
        connection.disconnect();
    }

    for (auto& [key, info] : spin_timers_)
    {
        info.second.disconnect();
    }

    for (auto const& [object, handler] : handlers_)
    {
        g_signal_handler_disconnect(object, handler);
    }
}

std::unique_ptr<PrefsDialog> PrefsDialog::create(Glib::RefPtr<Session> const& core)
{
    auto const builder = Gtk::Builder::create_from_resource(gtr_get_full_resource_path("PrefsDialog.ui"));
    return std::make_unique<PrefsDialog>(builder, core);
}

PrefsDialog::PrefsDialog(Glib::RefPtr<Gtk::Builder> const& builder, Glib::RefPtr<Session> const& core)
    : AdwDialogOwner(builder, "PrefsDialog")
    , impl_(std::make_unique<Impl>(builder, core))
{
}

PrefsDialog::~PrefsDialog() = default;
