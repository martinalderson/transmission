// This file Copyright © Transmission authors and contributors.
// It may be used under the MIT (SPDX: MIT) license.
// License text can be found in the licenses/ folder.

#include "Dialogs.h"

#include "Session.h"
#include "Utils.h"
#include <adwaita.h>

#include <glibmm/i18n.h>
#include <glibmm/ustring.h>

#include <fmt/format.h>

#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace
{

auto constexpr ConfirmResponse = "confirm";

} // namespace

void gtr_confirm(
    Gtk::Widget& parent,
    Glib::ustring const& heading,
    Glib::ustring const& body,
    Glib::ustring const& confirm_label,
    GtrConfirmStyle style,
    std::function<void()> on_confirm)
{
    auto* const dialog = ADW_ALERT_DIALOG(adw_alert_dialog_new(heading.c_str(), body.empty() ? nullptr : body.c_str()));
    adw_alert_dialog_add_responses(dialog, "cancel", _("_Cancel"), ConfirmResponse, confirm_label.c_str(), nullptr);
    adw_alert_dialog_set_response_appearance(
        dialog,
        ConfirmResponse,
        style == GtrConfirmStyle::Destructive ? ADW_RESPONSE_DESTRUCTIVE : ADW_RESPONSE_SUGGESTED);
    adw_alert_dialog_set_default_response(dialog, style == GtrConfirmStyle::Destructive ? "cancel" : ConfirmResponse);
    adw_alert_dialog_set_close_response(dialog, "cancel");

    adw_alert_dialog_choose(
        dialog,
        parent.gobj(),
        nullptr,
        [](GObject* source, GAsyncResult* result, gpointer user_data)
        {
            auto const callback = std::unique_ptr<std::function<void()>>(static_cast<std::function<void()>*>(user_data));
            if (std::string_view{ adw_alert_dialog_choose_finish(ADW_ALERT_DIALOG(source), result) } == ConfirmResponse)
            {
                (*callback)();
            }
        },
        new std::function<void()>(std::move(on_confirm)));
}

void gtr_alert(Gtk::Widget& parent, Glib::ustring const& heading, Glib::ustring const& body)
{
    auto* const dialog = adw_alert_dialog_new(heading.c_str(), body.empty() ? nullptr : body.c_str());
    adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialog), "close", _("_Close"));
    adw_dialog_present(dialog, parent.gobj());
}

void gtr_confirm_remove(
    Gtk::Widget& parent,
    Glib::RefPtr<Session> const& core,
    std::vector<tr_torrent_id_t> const& torrent_ids,
    bool delete_files)
{
    auto const count = torrent_ids.size();
    if (count == 0)
    {
        return;
    }

    size_t connected = 0;
    size_t incomplete = 0;
    // TODO(c++20) remove `torrents` local when tr_torrentStat() takes a span
    auto const torrents = core->find_torrents(torrent_ids);
    for (auto const& stat : tr_torrentStat(std::data(torrents), std::size(torrents)))
    {
        if (stat.left_until_done != 0)
        {
            ++incomplete;
        }

        if (stat.peers_connected != 0)
        {
            ++connected;
        }
    }

    auto const primary_text = fmt::format(
        fmt::runtime(
            !delete_files ? ngettext("Remove torrent?", "Remove {count:L} torrents?", count) :
                            ngettext(
                                "Delete this torrent's downloaded files?",
                                "Delete these {count:L} torrents' downloaded files?",
                                count)),
        fmt::arg("count", count));

    Glib::ustring secondary_text;
    if (incomplete == 0 && connected == 0)
    {
        secondary_text = ngettext(
            "Once removed, continuing the transfer will require the torrent file or magnet link.",
            "Once removed, continuing the transfers will require the torrent files or magnet links.",
            count);
    }
    else if (count == incomplete)
    {
        secondary_text = ngettext(
            "This torrent has not finished downloading.",
            "These torrents have not finished downloading.",
            count);
    }
    else if (count == connected)
    {
        secondary_text = ngettext("This torrent is connected to peers.", "These torrents are connected to peers.", count);
    }
    else
    {
        if (connected != 0)
        {
            secondary_text += ngettext(
                "One of these torrents is connected to peers.",
                "Some of these torrents are connected to peers.",
                connected);
        }

        if (connected != 0 && incomplete != 0)
        {
            secondary_text += "\n";
        }

        if (incomplete != 0)
        {
            secondary_text += ngettext(
                "One of these torrents has not finished downloading.",
                "Some of these torrents have not finished downloading.",
                incomplete);
        }
    }

    gtr_confirm(
        parent,
        primary_text,
        secondary_text,
        delete_files ? _("_Delete") : _("_Remove"),
        GtrConfirmStyle::Destructive,
        [core, torrent_ids, delete_files]()
        {
            for (auto const id : torrent_ids)
            {
                core->remove_torrent(id, delete_files);
            }
        });
}
