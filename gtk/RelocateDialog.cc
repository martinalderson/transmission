// This file Copyright © Mnemosyne LLC.
// It may be used under GPLv2 (SPDX: GPL-2.0-only), GPLv3 (SPDX: GPL-3.0-only),
// or any future license endorsed by Mnemosyne LLC.
// License text can be found in the licenses/ folder.

#include "RelocateDialog.h"

#include "Dialogs.h"
#include "PathButton.h"
#include "Prefs.h" /* gtr_pref_string_get */
#include "Session.h"
#include "Utils.h"

#include <glibmm/i18n.h>
#include <glibmm/main.h>
#include <glibmm/ustring.h>
#include <gtkmm/button.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/stack.h>

#include <fmt/format.h>

#include <memory>
#include <string>

namespace
{

std::string targetLocation;

}

class RelocateDialog::Impl
{
public:
    Impl(
        RelocateDialog& dialog,
        Glib::RefPtr<Gtk::Builder> const& builder,
        Glib::RefPtr<Session> const& core,
        std::vector<tr_torrent_id_t> const& torrent_ids);
    Impl(Impl&&) = delete;
    Impl(Impl const&) = delete;
    Impl& operator=(Impl&&) = delete;
    Impl& operator=(Impl const&) = delete;
    ~Impl();

private:
    void on_apply();
    bool onTimer();

    void startMovingNextTorrent();

private:
    RelocateDialog& dialog_;
    Glib::RefPtr<Session> const core_;
    std::vector<tr_torrent_id_t> torrent_ids_;

    int done_ = 0;
    bool do_move_ = false;
    sigc::connection timer_;
    PathButton* chooser_ = nullptr;
    Gtk::CheckButton* move_tb_ = nullptr;
    Gtk::Stack* stack_ = nullptr;
    Gtk::Widget* header_bar_ = nullptr;
    AdwStatusPage* progress_page_ = nullptr;
};

RelocateDialog::Impl::~Impl()
{
    timer_.disconnect();
}

/***
****
***/

void RelocateDialog::Impl::startMovingNextTorrent()
{
    auto* const tor = core_->find_torrent(torrent_ids_.back());

    if (tor != nullptr)
    {
        tr_torrentSetLocation(tor, targetLocation.c_str(), do_move_, &done_);

        auto const title = fmt::format(
            fmt::runtime(_("Moving '{torrent_name}'")),
            fmt::arg("torrent_name", tr_torrentName(tor)));
        adw_status_page_set_title(progress_page_, title.c_str());
    }

    torrent_ids_.pop_back();
}

/* every once in awhile, check to see if the move is done.
 * if so, close the dialog */
bool RelocateDialog::Impl::onTimer()
{
    if (done_ == TR_LOC_ERROR)
    {
        auto& parent = *dialog_.widget().get_parent();
        adw_dialog_force_close(dialog_.gobj());
        gtr_alert(parent, _("Couldn't Move Torrent"));
        return false;
    }

    if (done_ == TR_LOC_DONE)
    {
        if (!torrent_ids_.empty())
        {
            startMovingNextTorrent();
        }
        else
        {
            adw_dialog_force_close(dialog_.gobj());
            return false;
        }
    }

    return true;
}

void RelocateDialog::Impl::on_apply()
{
    auto const location = chooser_->get_filename();

    do_move_ = move_tb_->get_active();

    /* show that the work is in progress; it can't be cancelled */
    stack_->set_visible_child("progress");
    header_bar_->set_sensitive(false);
    adw_dialog_set_can_close(dialog_.gobj(), FALSE);

    /* remember this location for the next torrent */
    targetLocation = location;

    /* remember this location so that it can be the default next time */
    gtr_save_recent_dir("relocate", core_, location);

    /* start the move and periodically check its status */
    done_ = TR_LOC_DONE;
    timer_ = Glib::signal_timeout().connect_seconds(sigc::mem_fun(*this, &Impl::onTimer), 1);
    onTimer();
}

RelocateDialog::RelocateDialog(
    Glib::RefPtr<Gtk::Builder> const& builder,
    Glib::RefPtr<Session> const& core,
    std::vector<int> const& torrent_ids)
    : AdwDialogOwner(builder, "RelocateDialog")
    , impl_(std::make_unique<Impl>(*this, builder, core, torrent_ids))
{
}

RelocateDialog::~RelocateDialog() = default;

std::unique_ptr<RelocateDialog> RelocateDialog::create(
    Glib::RefPtr<Session> const& core,
    std::vector<tr_torrent_id_t> const& torrent_ids)
{
    auto const builder = Gtk::Builder::create_from_resource(gtr_get_full_resource_path("RelocateDialog.ui"));
    return std::make_unique<RelocateDialog>(builder, core, torrent_ids);
}

RelocateDialog::Impl::Impl(
    RelocateDialog& dialog,
    Glib::RefPtr<Gtk::Builder> const& builder,
    Glib::RefPtr<Session> const& core,
    std::vector<tr_torrent_id_t> const& torrent_ids)
    : dialog_(dialog)
    , core_(core)
    , torrent_ids_(torrent_ids)
    , chooser_(gtr_get_widget_derived<PathButton>(builder, "new_location_button"))
    , move_tb_(gtr_get_widget<Gtk::CheckButton>(builder, "move_data_radio"))
    , stack_(gtr_get_widget<Gtk::Stack>(builder, "stack"))
    , header_bar_(gtr_get_widget<Gtk::Widget>(builder, "header_bar"))
    , progress_page_(ADW_STATUS_PAGE(gtr_get_widget<Gtk::Widget>(builder, "progress_page")->gobj()))
{
    gtr_get_widget<Gtk::Button>(builder, "cancel_button")->signal_clicked().connect([this]() { dialog_.close(); });
    gtr_get_widget<Gtk::Button>(builder, "apply_button")->signal_clicked().connect(sigc::mem_fun(*this, &Impl::on_apply));

    auto recent_dirs = gtr_get_recent_dirs("relocate");
    if (recent_dirs.empty())
    {
        /* default to download dir */
        chooser_->set_filename(gtr_pref_string_get(TR_KEY_download_dir));
    }
    else
    {
        /* set last used as target */
        chooser_->set_filename(recent_dirs.front());
        recent_dirs.pop_front();

        /* add remaining as shortcut */
        chooser_->set_shortcut_folders(recent_dirs);
    }
}
