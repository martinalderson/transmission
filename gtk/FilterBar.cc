// This file Copyright © Mnemosyne LLC.
// It may be used under GPLv2 (SPDX: GPL-2.0-only), GPLv3 (SPDX: GPL-3.0-only),
// or any future license endorsed by Mnemosyne LLC.
// License text can be found in the licenses/ folder.

#include "FilterBar.h"

#include "FilterListModel.hh"
#include "Session.h"
#include "Torrent.h"
#include "TorrentFilter.h"
#include "Utils.h"

#include <libtransmission-app/display-modes.h>

#include <gdkmm/pixbuf.h>
#include <gdkmm/texture.h>
#include <glibmm/i18n.h>
#include <glibmm/main.h>
#include <glibmm/unicode.h>
#include <glibmm/ustring.h>
#include <gtkmm/image.h>
#include <gtkmm/label.h>
#include <gtkmm/listbox.h>
#include <gtkmm/listboxrow.h>

#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <ranges>
#include <string>
#include <unordered_map>
#include <vector>

using namespace tr::app;

namespace
{

using TrackerType = TorrentFilter::Tracker;

struct ShowModeInfo
{
    ShowMode show_mode;
    char const* context;
    char const* name;
    char const* icon_name;
};

auto constexpr ShowModes = std::array<ShowModeInfo, ShowModeCount>({ {
    { .show_mode = ShowMode::ShowAll, .context = nullptr, .name = N_("All"), .icon_name = "view-list-bullet-symbolic" },
    { .show_mode = ShowMode::ShowActive,
      .context = nullptr,
      .name = N_("Active"),
      .icon_name = "network-transmit-receive-symbolic" },
    { .show_mode = ShowMode::ShowDownloading,
      .context = "Verb",
      .name = NC_("Verb", "Downloading"),
      .icon_name = "tr-download-symbolic" },
    { .show_mode = ShowMode::ShowSeeding,
      .context = "Verb",
      .name = NC_("Verb", "Seeding"),
      .icon_name = "tr-upload-symbolic" },
    { .show_mode = ShowMode::ShowPaused,
      .context = nullptr,
      .name = N_("Paused"),
      .icon_name = "media-playback-pause-symbolic" },
    { .show_mode = ShowMode::ShowFinished, .context = nullptr, .name = N_("Finished"), .icon_name = "object-select-symbolic" },
    { .show_mode = ShowMode::ShowVerifying,
      .context = "Verb",
      .name = NC_("Verb", "Verifying"),
      .icon_name = "view-refresh-symbolic" },
    { .show_mode = ShowMode::ShowError, .context = nullptr, .name = N_("Error"), .icon_name = "dialog-warning-symbolic" },
} });

// A sidebar row: icon, name, and a right-aligned item count.
struct SidebarRow
{
    Gtk::ListBoxRow* row = nullptr;
    Gtk::Image* icon = nullptr;
    Gtk::Label* count = nullptr;
    int count_value = -1;

    void set_count(int value)
    {
        if (value != count_value)
        {
            count_value = value;
            count->set_text(fmt::format("{:L}", value));
        }
    }
};

SidebarRow make_sidebar_row(Glib::ustring const& name)
{
    auto result = SidebarRow{};

    auto* const box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 12);

    result.icon = Gtk::make_managed<Gtk::Image>();
    box->append(*result.icon);

    auto* const label = Gtk::make_managed<Gtk::Label>(name);
    label->set_xalign(0);
    label->set_hexpand(true);
    label->set_ellipsize(Pango::EllipsizeMode::END);
    box->append(*label);

    result.count = Gtk::make_managed<Gtk::Label>();
    result.count->add_css_class("tr-sidebar-count");
    result.count->add_css_class("numeric");
    box->append(*result.count);

    result.row = Gtk::make_managed<Gtk::ListBoxRow>();
    result.row->set_child(*box);
    result.row->set_tooltip_text(name);

    return result;
}

// Human-readable tracker name, e.g. "Legaltorrents" for "legaltorrents".
Glib::ustring get_name_from_host(std::string const& host)
{
    auto name = host;

    if (!name.empty())
    {
        name.front() = Glib::Ascii::toupper(name.front());
    }

    return name;
}

} // namespace

class FilterBar::Impl
{
    using FilterModel = Gtk::FilterListModel;

    struct SiteInfo
    {
        int count = 0;
        std::string sitename;
        std::string announce_url;
    };

public:
    Impl(FilterBar& widget, Glib::RefPtr<Session> const& core);
    Impl(Impl&&) = delete;
    Impl(Impl const&) = delete;
    Impl& operator=(Impl&&) = delete;
    Impl& operator=(Impl const&) = delete;
    ~Impl();

    [[nodiscard]] Glib::RefPtr<FilterModel> get_filter_model() const
    {
        return filter_model_;
    }

    void set_search_text(Glib::ustring const& text)
    {
        filter_->set_text(text);
    }

    void reset();

    auto& signal_activated()
    {
        return signal_activated_;
    }

private:
    template<typename T>
    T* get_template_child(char const* name) const;

    void build_status_rows();
    void update_status_counts();

    void update_trackers();
    void rebuild_tracker_rows(std::vector<SiteInfo> const& sites);
    void on_favicon_ready(std::string const& sitename, Glib::RefPtr<Gdk::Pixbuf> const* pixbuf);

    void on_status_row_selected(Gtk::ListBoxRow* row);
    void on_tracker_row_selected(Gtk::ListBoxRow* row);

    void update_filter_models(Torrent::ChangeFlags changes);
    void update_filter_models_idle(Torrent::ChangeFlags changes);

private:
    FilterBar& widget_;
    Glib::RefPtr<Session> const core_;

    Gtk::ListBox* status_list_ = nullptr;
    Gtk::ListBox* tracker_list_ = nullptr;
    Gtk::Label* tracker_header_ = nullptr;

    std::array<SidebarRow, ShowModeCount> status_rows_ = {};

    SidebarRow all_trackers_row_;
    std::vector<std::string> tracker_sitenames_; // in the same order as the rows following all_trackers_row_
    std::unordered_map<std::string, SidebarRow> tracker_rows_;

    Glib::RefPtr<TorrentFilter> filter_ = TorrentFilter::create();
    Glib::RefPtr<FilterListModel<Torrent>> filter_model_;

    sigc::signal<void()> signal_activated_;

    Torrent::ChangeFlags pending_changes_;
    sigc::connection update_filter_models_tag_;
    sigc::connection update_filter_models_on_add_remove_tag_;
    sigc::connection update_filter_models_on_change_tag_;
};

// --- Status

void FilterBar::Impl::build_status_rows()
{
    for (size_t i = 0; i < std::size(ShowModes); ++i)
    {
        auto const& info = ShowModes.at(i);
        auto const name = Glib::ustring(
            info.context != nullptr ? g_dpgettext2(nullptr, info.context, info.name) : _(info.name));

        auto& row = status_rows_.at(i);
        row = make_sidebar_row(name);
        row.icon->set_from_icon_name(info.icon_name);
        status_list_->append(*row.row);
    }

    status_list_->select_row(*status_rows_.front().row);
}

void FilterBar::Impl::update_status_counts()
{
    auto const torrents_model = core_->get_model();
    auto counts = std::array<int, ShowModeCount>{};

    for (auto i = 0U, count = torrents_model->get_n_items(); i < count; ++i)
    {
        auto const torrent = gtr_ptr_dynamic_cast<Torrent>(torrents_model->get_object(i));
        if (torrent == nullptr)
        {
            continue;
        }

        for (size_t j = 0; j < std::size(ShowModes); ++j)
        {
            if (TorrentFilter::match_mode(*torrent, ShowModes.at(j).show_mode))
            {
                ++counts.at(j);
            }
        }
    }

    for (size_t i = 0; i < std::size(ShowModes); ++i)
    {
        status_rows_.at(i).set_count(counts.at(i));
    }
}

void FilterBar::Impl::on_status_row_selected(Gtk::ListBoxRow* row)
{
    auto mode = ShowMode::ShowAll;

    if (row != nullptr)
    {
        if (auto const index = static_cast<size_t>(row->get_index()); index < std::size(ShowModes))
        {
            mode = ShowModes.at(index).show_mode;
        }
    }

    filter_->set_mode(mode);
}

// --- Trackers

void FilterBar::Impl::update_trackers()
{
    auto const torrents_model = core_->get_model();

    // Tally how many torrents use each tracker site.
    auto n_torrents = 0;
    auto site_infos = std::unordered_map<std::string /*sitename*/, SiteInfo>{};
    for (auto i = 0U, count = torrents_model->get_n_items(); i < count; ++i)
    {
        auto const torrent = gtr_ptr_dynamic_cast<Torrent>(torrents_model->get_object(i));
        if (torrent == nullptr)
        {
            continue;
        }

        auto const& raw_torrent = torrent->get_underlying();

        auto site_to_announce = std::map<std::string, std::string>{};
        for (size_t j = 0, n = tr_torrentTrackerCount(&raw_torrent); j < n; ++j)
        {
            auto const view = tr_torrentTracker(&raw_torrent, j);
            site_to_announce.try_emplace(std::data(view.sitename), view.announce);
        }

        for (auto const& [sitename, announce_url] : site_to_announce)
        {
            auto& info = site_infos[sitename];
            info.sitename = sitename;
            info.announce_url = announce_url;
            ++info.count;
        }

        ++n_torrents;
    }

    auto sites = std::vector<SiteInfo>{};
    sites.reserve(std::size(site_infos));
    std::ranges::transform(site_infos, std::back_inserter(sites), [](auto const& it) { return it.second; });
    std::ranges::sort(sites, {}, &SiteInfo::sitename);

    all_trackers_row_.set_count(n_torrents);

    auto const same_sites = std::ranges::equal(sites, tracker_sitenames_, {}, &SiteInfo::sitename);
    if (!same_sites)
    {
        rebuild_tracker_rows(sites);
    }

    for (auto const& site : sites)
    {
        tracker_rows_.at(site.sitename).set_count(site.count);
    }

    tracker_header_->set_visible(!sites.empty());
    tracker_list_->set_visible(!sites.empty());
}

void FilterBar::Impl::rebuild_tracker_rows(std::vector<SiteInfo> const& sites)
{
    auto selected_sitename = std::string{};
    if (auto const* const selected = tracker_list_->get_selected_row(); selected != nullptr && selected->get_index() > 0)
    {
        selected_sitename = tracker_sitenames_.at(selected->get_index() - 1);
    }

    for (auto const& [sitename, row] : tracker_rows_)
    {
        tracker_list_->remove(*row.row);
    }

    tracker_rows_.clear();
    tracker_sitenames_.clear();

    auto* row_to_select = all_trackers_row_.row;

    for (auto const& site : sites)
    {
        auto row = make_sidebar_row(get_name_from_host(site.sitename));
        row.icon->set_from_icon_name("network-server-symbolic");
        tracker_list_->append(*row.row);

        if (site.sitename == selected_sitename)
        {
            row_to_select = row.row;
        }

        tracker_sitenames_.push_back(site.sitename);
        tracker_rows_.try_emplace(site.sitename, row);

        core_->favicon_cache().load(
            site.announce_url,
            [this, sitename = site.sitename](auto const* pixbuf) { on_favicon_ready(sitename, pixbuf); });
    }

    tracker_list_->select_row(*row_to_select);
}

void FilterBar::Impl::on_favicon_ready(std::string const& sitename, Glib::RefPtr<Gdk::Pixbuf> const* pixbuf)
{
    if (pixbuf == nullptr || *pixbuf == nullptr)
    {
        return;
    }

    if (auto const iter = tracker_rows_.find(sitename); iter != tracker_rows_.end())
    {
        iter->second.icon->set(Gdk::Texture::create_for_pixbuf(*pixbuf));
    }
}

void FilterBar::Impl::on_tracker_row_selected(Gtk::ListBoxRow* row)
{
    if (row == nullptr || row->get_index() <= 0)
    {
        filter_->set_tracker(TrackerType::ALL, {});
    }
    else
    {
        filter_->set_tracker(TrackerType::HOST, tracker_sitenames_.at(row->get_index() - 1));
    }
}

// ---

void FilterBar::Impl::reset()
{
    status_list_->select_row(*status_rows_.front().row);
    tracker_list_->select_row(*all_trackers_row_.row);
}

void FilterBar::Impl::update_filter_models(Torrent::ChangeFlags changes)
{
    static auto TR_CONSTEXPR23 show_mode_flags = Torrent::ChangeFlag::ACTIVE_PEERS_DOWN | Torrent::ChangeFlag::ACTIVE_PEERS_UP |
        Torrent::ChangeFlag::ACTIVE | Torrent::ChangeFlag::ACTIVITY | Torrent::ChangeFlag::ERROR_CODE |
        Torrent::ChangeFlag::FINISHED;
    static auto constexpr tracker_flags = Torrent::ChangeFlag::TRACKERS;

    if (changes.test(show_mode_flags))
    {
        update_status_counts();
    }

    if (changes.test(tracker_flags))
    {
        update_trackers();
    }

    filter_->update(changes);
}

void FilterBar::Impl::update_filter_models_idle(Torrent::ChangeFlags changes)
{
    pending_changes_ |= changes;

    if (!update_filter_models_tag_.connected())
    {
        update_filter_models_tag_ = Glib::signal_idle().connect(
            [this]()
            {
                auto const pending = pending_changes_;
                pending_changes_ = {};
                update_filter_models(pending);
                return false;
            });
    }
}

/***
****
***/

FilterBarExtraInit::FilterBarExtraInit()
    : ExtraClassInit(&FilterBarExtraInit::class_init, nullptr, &FilterBarExtraInit::instance_init)
{
}

void FilterBarExtraInit::class_init(void* klass, void* /*user_data*/)
{
    auto* const widget_klass = GTK_WIDGET_CLASS(klass);

    gtk_widget_class_set_template_from_resource(widget_klass, gtr_get_full_resource_path("FilterBar.ui").c_str());

    gtk_widget_class_bind_template_child_full(widget_klass, "status_list", FALSE, 0);
    gtk_widget_class_bind_template_child_full(widget_klass, "tracker_list", FALSE, 0);
    gtk_widget_class_bind_template_child_full(widget_klass, "tracker_header", FALSE, 0);
}

void FilterBarExtraInit::instance_init(GTypeInstance* instance, void* /*klass*/)
{
    gtk_widget_init_template(GTK_WIDGET(instance));
}

/***
****
***/

FilterBar::FilterBar()
    : Glib::ObjectBase(typeid(FilterBar))
{
}

FilterBar::FilterBar(
    BaseObjectType* cast_item,
    Glib::RefPtr<Gtk::Builder> const& /*builder*/,
    Glib::RefPtr<Session> const& core)
    : Glib::ObjectBase(typeid(FilterBar))
    , Gtk::Box(cast_item)
    , impl_(std::make_unique<Impl>(*this, core))
{
}

FilterBar::~FilterBar() = default;

Glib::RefPtr<FilterBar::Model> FilterBar::get_filter_model() const
{
    return impl_->get_filter_model();
}

void FilterBar::set_search_text(Glib::ustring const& text)
{
    impl_->set_search_text(text);
}

void FilterBar::reset()
{
    impl_->reset();
}

sigc::signal<void()>& FilterBar::signal_activated()
{
    return impl_->signal_activated();
}

FilterBar::Impl::Impl(FilterBar& widget, Glib::RefPtr<Session> const& core)
    : widget_(widget)
    , core_(core)
    , status_list_(get_template_child<Gtk::ListBox>("status_list"))
    , tracker_list_(get_template_child<Gtk::ListBox>("tracker_list"))
    , tracker_header_(get_template_child<Gtk::Label>("tracker_header"))
{
    build_status_rows();

    all_trackers_row_ = make_sidebar_row(_("All Trackers"));
    all_trackers_row_.icon->set_from_icon_name("network-workgroup-symbolic");
    tracker_list_->append(*all_trackers_row_.row);
    tracker_list_->select_row(*all_trackers_row_.row);

    update_status_counts();
    update_trackers();

    filter_model_ = FilterListModel<Torrent>::create(core_->get_sorted_model(), filter_);

    status_list_->signal_row_selected().connect(sigc::mem_fun(*this, &Impl::on_status_row_selected));
    tracker_list_->signal_row_selected().connect(sigc::mem_fun(*this, &Impl::on_tracker_row_selected));
    status_list_->signal_row_activated().connect([this](auto* /*row*/) { signal_activated_.emit(); });
    tracker_list_->signal_row_activated().connect([this](auto* /*row*/) { signal_activated_.emit(); });

    update_filter_models_on_add_remove_tag_ = core_->get_model()->signal_items_changed().connect(
        [this](guint /*position*/, guint /*removed*/, guint /*added*/) { update_filter_models_idle(~Torrent::ChangeFlags()); });
    update_filter_models_on_change_tag_ = core_->signal_torrents_changed().connect(
        sigc::hide<0>(sigc::mem_fun(*this, &Impl::update_filter_models_idle)));
}

FilterBar::Impl::~Impl()
{
    update_filter_models_on_change_tag_.disconnect();
    update_filter_models_on_add_remove_tag_.disconnect();
    update_filter_models_tag_.disconnect();
}

template<typename T>
T* FilterBar::Impl::get_template_child(char const* name) const
{
    auto full_type_name = std::string("gtkmm__CustomObject_");
    Glib::append_canonical_typename(full_type_name, typeid(FilterBar).name());

    return Glib::wrap(G_TYPE_CHECK_INSTANCE_CAST(
        gtk_widget_get_template_child(GTK_WIDGET(widget_.gobj()), g_type_from_name(full_type_name.c_str()), name),
        T::get_base_type(),
        typename T::BaseObjectType));
}
