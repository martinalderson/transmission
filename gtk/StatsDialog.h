// This file Copyright © Mnemosyne LLC.
// It may be used under GPLv2 (SPDX: GPL-2.0-only), GPLv3 (SPDX: GPL-3.0-only),
// or any future license endorsed by Mnemosyne LLC.
// License text can be found in the licenses/ folder.

#pragma once

#include "AdwDialogOwner.h"

#include <glibmm/refptr.h>
#include <gtkmm/builder.h>

#include <memory>

class Session;

class StatsDialog : public AdwDialogOwner
{
public:
    StatsDialog(Glib::RefPtr<Gtk::Builder> const& builder, Glib::RefPtr<Session> const& core);
    StatsDialog(StatsDialog&&) = delete;
    StatsDialog(StatsDialog const&) = delete;
    StatsDialog& operator=(StatsDialog&&) = delete;
    StatsDialog& operator=(StatsDialog const&) = delete;
    ~StatsDialog() override;

    static std::unique_ptr<StatsDialog> create(Glib::RefPtr<Session> const& core);

private:
    class Impl;
    std::unique_ptr<Impl> const impl_;
};
