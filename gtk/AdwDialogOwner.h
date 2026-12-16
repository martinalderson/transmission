// This file Copyright © Transmission authors and contributors.
// It may be used under the MIT (SPDX: MIT) license.
// License text can be found in the licenses/ folder.

#pragma once

#include <adwaita.h>

#include <glibmm/refptr.h>
#include <glibmm/ustring.h>
#include <gtkmm/builder.h>
#include <gtkmm/widget.h>

#include <memory>

// Owns an AdwDialog built from a GtkBuilder resource.
// gtkmm has no AdwDialog wrapper, so dialog classes hold one instead of deriving from it.
class AdwDialogOwner
{
public:
    AdwDialogOwner(AdwDialogOwner&&) = delete;
    AdwDialogOwner(AdwDialogOwner const&) = delete;
    AdwDialogOwner& operator=(AdwDialogOwner&&) = delete;
    AdwDialogOwner& operator=(AdwDialogOwner const&) = delete;
    virtual ~AdwDialogOwner();

    void present(Gtk::Widget& parent);
    void close();

    // Emitted after the dialog has closed; it is safe to destroy the owner from a handler.
    sigc::signal<void()>& signal_closed();

    [[nodiscard]] AdwDialog* gobj() const
    {
        return dialog_;
    }

    [[nodiscard]] Gtk::Widget& widget() const;

protected:
    AdwDialogOwner(Glib::RefPtr<Gtk::Builder> const& builder, char const* id);

private:
    AdwDialog* const dialog_;
    sigc::signal<void()> signal_closed_;
};

// Presents the dialog and keeps it alive until it closes.
template<typename T>
void gtr_present_dialog(std::unique_ptr<T> dialog, Gtk::Widget& parent)
{
    auto shared = std::shared_ptr<T>(std::move(dialog));
    shared->signal_closed().connect([shared]() mutable { shared.reset(); });
    shared->present(parent);
}
