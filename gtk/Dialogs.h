// This file Copyright © Transmission authors and contributors.
// It may be used under the MIT (SPDX: MIT) license.
// License text can be found in the licenses/ folder.

#pragma once

#include <libtransmission/transmission.h>

#include <glibmm/refptr.h>
#include <glibmm/ustring.h>
#include <gtkmm/widget.h>

#include <functional>
#include <vector>

class Session;

enum class GtrConfirmStyle : uint8_t
{
    Suggested,
    Destructive,
};

/**
 * Show an alert with a Cancel button and a confirm button; `on_confirm` runs if the latter is chosen.
 */
void gtr_confirm(
    Gtk::Widget& parent,
    Glib::ustring const& heading,
    Glib::ustring const& body,
    Glib::ustring const& confirm_label,
    GtrConfirmStyle style,
    std::function<void()> on_confirm);

/**
 * Show an alert with a single Close button.
 */
void gtr_alert(Gtk::Widget& parent, Glib::ustring const& heading, Glib::ustring const& body = {});

/**
 * Prompt the user to confirm removing a torrent.
 */
void gtr_confirm_remove(
    Gtk::Widget& parent,
    Glib::RefPtr<Session> const& core,
    std::vector<tr_torrent_id_t> const& torrent_ids,
    bool delete_files);
