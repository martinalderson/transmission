// This file Copyright © Transmission authors and contributors.
// It may be used under the MIT (SPDX: MIT) license.
// License text can be found in the licenses/ folder.

#include "AdwDialogOwner.h"

#include <glibmm/main.h>
#include <glibmm/wrap.h>

AdwDialogOwner::AdwDialogOwner(Glib::RefPtr<Gtk::Builder> const& builder, char const* id)
    : dialog_(ADW_DIALOG(g_object_ref(builder->get_object(id)->gobj())))
{
    g_signal_connect_swapped(
        dialog_,
        "closed",
        G_CALLBACK(+[](AdwDialogOwner* self)
                   {
                       // Defer so handlers may destroy the owner without unwinding through it.
                       Glib::signal_idle().connect_once([signal = self->signal_closed_]() mutable { signal.emit(); });
                   }),
        this);
}

AdwDialogOwner::~AdwDialogOwner()
{
    g_signal_handlers_disconnect_by_data(dialog_, this);

    if (gtk_widget_get_parent(GTK_WIDGET(dialog_)) != nullptr)
    {
        adw_dialog_force_close(dialog_);
    }

    g_object_unref(dialog_);
}

void AdwDialogOwner::present(Gtk::Widget& parent)
{
    adw_dialog_present(dialog_, parent.gobj());
}

void AdwDialogOwner::close()
{
    adw_dialog_close(dialog_);
}

sigc::signal<void()>& AdwDialogOwner::signal_closed()
{
    return signal_closed_;
}

Gtk::Widget& AdwDialogOwner::widget() const
{
    return *Glib::wrap(GTK_WIDGET(dialog_));
}
