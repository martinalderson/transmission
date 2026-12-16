// This file Copyright © Mnemosyne LLC.
// It may be used under GPLv2 (SPDX: GPL-2.0-only), GPLv3 (SPDX: GPL-3.0-only),
// or any future license endorsed by Mnemosyne LLC.
// License text can be found in the licenses/ folder.

#include "MakeDialog.h"

#include "PathButton.h"
#include "PrefsDialog.h"
#include "Session.h"
#include "Utils.h"
#include <adwaita.h>

#include <libtransmission/transmission.h>
#include <libtransmission/error.h>
#include <libtransmission/makemeta.h>
#include <libtransmission/values.h>

#include <giomm/file.h>
#include <glibmm/convert.h>
#include <glibmm/fileutils.h>
#include <glibmm/i18n.h>
#include <glibmm/main.h>
#include <glibmm/miscutils.h>
#include <glibmm/ustring.h>
#include <glibmm/value.h>
#include <glibmm/vectorutils.h>
#include <gtkmm/adjustment.h>
#include <gtkmm/button.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/droptarget.h>
#include <gtkmm/progressbar.h>
#include <gtkmm/scale.h>
#include <gtkmm/stack.h>
#include <gtkmm/textbuffer.h>
#include <gtkmm/textview.h>

#include <fmt/format.h>

#include <chrono>
#include <cmath>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

using namespace std::literals;
using namespace tr::Values;

using FileListValue = Glib::Value<GSList*>;
using FileListHandler = Glib::SListHandler<Glib::RefPtr<Gio::File>>;

class MakeDialog::Impl
{
public:
    Impl(MakeDialog& dialog, Glib::RefPtr<Gtk::Builder> const& builder, Glib::RefPtr<Session> const& core);
    Impl(Impl&&) = delete;
    Impl(Impl const&) = delete;
    Impl& operator=(Impl&&) = delete;
    Impl& operator=(Impl const&) = delete;
    ~Impl();

private:
    void onSourceToggled(Gtk::CheckButton* tb, PathButton* chooser);
    void onChooserChosen(PathButton* chooser);
    void onCreate();

    bool on_drag_data_received(Glib::ValueBase const& value, double x, double y);

    bool set_dropped_source_path(std::string const& filename);

    void updatePiecesLabel();

    void setFilename(std::string_view filename);

    void configurePieceSizeScale(uint32_t piece_size);
    void onPieceSizeUpdated();

    // progress page

    bool onProgressRefresh();
    void showForm();
    void cancelChecksums();
    void addTorrent();

private:
    MakeDialog& dialog_;
    Glib::RefPtr<Session> const core_;

    Gtk::CheckButton* file_radio_ = nullptr;
    PathButton* file_chooser_ = nullptr;
    Gtk::CheckButton* folder_radio_ = nullptr;
    PathButton* folder_chooser_ = nullptr;
    AdwPreferencesGroup* source_group_ = nullptr;
    AdwActionRow* piece_size_row_ = nullptr;
    Gtk::Scale* piece_size_scale_ = nullptr;
    PathButton* destination_chooser_ = nullptr;
    AdwEntryRow* comment_entry_ = nullptr;
    AdwSwitchRow* private_check_ = nullptr;
    AdwEntryRow* source_entry_ = nullptr;
    Gtk::Button* create_button_ = nullptr;
    Gtk::Widget* header_bar_ = nullptr;
    Gtk::Stack* stack_ = nullptr;
    Glib::RefPtr<Gtk::TextBuffer> announce_text_buffer_;
    std::optional<tr_metainfo_builder> builder_;

    AdwStatusPage* progress_page_ = nullptr;
    Gtk::ProgressBar* progress_bar_ = nullptr;
    Gtk::Button* progress_cancel_button_ = nullptr;
    Gtk::Button* progress_close_button_ = nullptr;
    Gtk::Button* progress_add_button_ = nullptr;
    std::future<tr_error> future_;
    std::string target_;
    bool success_ = false;
    sigc::connection progress_tag_;
};

/***
****  Progress
***/

bool MakeDialog::Impl::onProgressRefresh()
{
    auto const is_done = !future_.valid() || future_.wait_for(std::chrono::seconds(0)) == std::future_status::ready;

    if (is_done)
    {
        progress_tag_.disconnect();
    }

    auto percent_done = 1.0;
    auto piece_index = tr_piece_index_t{};

    if (!is_done)
    {
        auto const [current, total] = builder_->checksum_status();
        percent_done = static_cast<double>(current) / total;
        piece_index = current;
    }

    auto str = std::string{};
    auto success = false;
    auto const base = Glib::path_get_basename(builder_->top());
    if (!is_done)
    {
        str = fmt::format(fmt::runtime(_("Creating '{path}'")), fmt::arg("path", base));
    }
    else
    {
        auto error = future_.get();

        if (!error)
        {
            builder_->save(target_, &error);
        }

        if (!error)
        {
            str = fmt::format(fmt::runtime(_("Created '{path}'")), fmt::arg("path", base));
            success = true;
        }
        else
        {
            str = fmt::format(
                fmt::runtime(_("Couldn't create '{path}': {error} ({error_code})")),
                fmt::arg("path", base),
                fmt::arg("error", error.message()),
                fmt::arg("error_code", error.code()));
        }

        adw_status_page_set_paintable(progress_page_, nullptr);
        adw_status_page_set_icon_name(progress_page_, success ? "object-select-symbolic" : "dialog-error-symbolic");
    }

    adw_status_page_set_title(progress_page_, str.c_str());

    // how much data has been scanned to generate checksums
    str = piece_index == 0 ?
        std::string{} :
        fmt::format(
            fmt::runtime(_("Scanned {file_size}")),
            fmt::arg("file_size", tr_strlsize(static_cast<uint64_t>(piece_index) * builder_->piece_size())));
    adw_status_page_set_description(progress_page_, str.c_str());

    progress_bar_->set_fraction(percent_done);
    progress_bar_->set_visible(!is_done);
    progress_cancel_button_->set_visible(!is_done);
    progress_close_button_->set_visible(is_done);
    progress_add_button_->set_visible(is_done && success);

    if (is_done)
    {
        (success ? progress_add_button_ : progress_close_button_)->grab_focus();
    }

    success_ = success;
    return true;
}

void MakeDialog::Impl::showForm()
{
    progress_tag_.disconnect();
    stack_->set_visible_child("form");
    header_bar_->set_visible(true);
}

void MakeDialog::Impl::cancelChecksums()
{
    if (future_.valid())
    {
        builder_->cancel_checksums();
        future_.wait();
        future_ = {};
    }
}

void MakeDialog::Impl::addTorrent()
{
    tr_ctor* ctor = tr_ctorNew(core_->get_session());
    tr_ctorSetMetainfoFromFile(ctor, target_);
    tr_ctorSetDownloadDir(ctor, TR_FORCE, Glib::path_get_dirname(builder_->top()));
    core_->add_ctor(ctor);
}

void MakeDialog::Impl::onCreate()
{
    if (!builder_.has_value())
    {
        return;
    }

    // destination file
    auto const dir = destination_chooser_->get_filename();
    auto const base = Glib::path_get_basename(builder_->top());
    target_ = fmt::format("{:s}/{:s}.torrent", dir, base);

    // build the announce list
    auto trackers = tr_announce_list{};
    trackers.parse(announce_text_buffer_->get_text(false).raw());
    builder_->set_announce_list(std::move(trackers));

    if (auto const comment = gtr_str_strip(std::string_view(gtk_editable_get_text(GTK_EDITABLE(comment_entry_))));
        !comment.empty())
    {
        builder_->set_comment(comment);
    }

    if (auto const source = gtr_str_strip(std::string_view(gtk_editable_get_text(GTK_EDITABLE(source_entry_))));
        !source.empty())
    {
        builder_->set_source(source);
    }

    builder_->set_private(adw_switch_row_get_active(private_check_) != FALSE);

    // build the .torrent
    future_ = builder_->make_checksums();
    success_ = false;

    adw_status_page_set_icon_name(progress_page_, nullptr);
    auto* const spinner = adw_spinner_paintable_new(GTK_WIDGET(progress_page_));
    adw_status_page_set_paintable(progress_page_, GDK_PAINTABLE(spinner));
    g_object_unref(spinner);

    header_bar_->set_visible(false);
    stack_->set_visible_child("progress");
    progress_cancel_button_->grab_focus();

    progress_tag_ = Glib::signal_timeout().connect_seconds(
        sigc::mem_fun(*this, &Impl::onProgressRefresh),
        SECONDARY_WINDOW_REFRESH_INTERVAL_SECONDS);
    onProgressRefresh();
}

/***
****  Form
***/

void MakeDialog::Impl::updatePiecesLabel()
{
    auto gstr = Glib::ustring();

    if (!builder_.has_value() || std::empty(builder_->top()))
    {
        gstr += _("No source selected");
        gtk_widget_set_visible(GTK_WIDGET(piece_size_row_), FALSE);
    }
    else
    {
        gstr += fmt::format(
            fmt::runtime(ngettext(
                "{total_size} in {file_count:L} file",
                "{total_size} in {file_count:L} files",
                builder_->file_count())),
            fmt::arg("total_size", tr_strlsize(builder_->total_size())),
            fmt::arg("file_count", builder_->file_count()));
        gstr += ' ';
        gstr += fmt::format(
            fmt::runtime(ngettext(
                "({piece_count} BitTorrent piece @ {piece_size})",
                "({piece_count} BitTorrent pieces @ {piece_size})",
                builder_->piece_count())),
            fmt::arg("piece_count", builder_->piece_count()),
            fmt::arg("piece_size", Memory{ builder_->piece_size(), Memory::Units::Bytes }.to_string()));
        adw_action_row_set_subtitle(
            piece_size_row_,
            Memory{ builder_->piece_size(), Memory::Units::Bytes }.to_string().c_str());
    }

    adw_preferences_group_set_description(source_group_, gstr.c_str());
    create_button_->set_sensitive(builder_.has_value());
}

void MakeDialog::Impl::configurePieceSizeScale(uint32_t piece_size)
{
    // the below lower & upper bounds would allow piece size selection between approx 16KiB - 256MiB
    auto adjustment = Gtk::Adjustment::create(log2(piece_size), 14, 28, 1.0, 1.0);
    piece_size_scale_->set_adjustment(adjustment);
    gtk_widget_set_visible(GTK_WIDGET(piece_size_row_), TRUE);
}

void MakeDialog::Impl::setFilename(std::string_view filename)
{
    builder_.reset();

    if (!filename.empty())
    {
        builder_.emplace(filename);
        configurePieceSizeScale(builder_->piece_size());
    }

    updatePiecesLabel();
}

void MakeDialog::Impl::onChooserChosen(PathButton* chooser)
{
    setFilename(chooser->get_filename());
}

void MakeDialog::Impl::onSourceToggled(Gtk::CheckButton* tb, PathButton* chooser)
{
    if (tb->get_active())
    {
        onChooserChosen(chooser);
    }
}

bool MakeDialog::Impl::set_dropped_source_path(std::string const& filename)
{
    if (Glib::file_test(filename, Glib::FileTest::IS_DIR))
    {
        /* a directory was dragged onto the dialog... */
        folder_radio_->set_active(true);
        folder_chooser_->set_filename(filename);
        return true;
    }

    if (Glib::file_test(filename, Glib::FileTest::IS_REGULAR))
    {
        /* a file was dragged on to the dialog... */
        file_radio_->set_active(true);
        file_chooser_->set_filename(filename);
        return true;
    }

    return false;
}

bool MakeDialog::Impl::on_drag_data_received(Glib::ValueBase const& value, double /*x*/, double /*y*/)
{
    if (G_VALUE_HOLDS(value.gobj(), GDK_TYPE_FILE_LIST))
    {
        FileListValue files_value;
        files_value.init(value.gobj());
        if (auto const files = FileListHandler::slist_to_vector(files_value.get(), Glib::OwnershipType::OWNERSHIP_NONE);
            !files.empty())
        {
            return set_dropped_source_path(files.front()->get_path());
        }
    }

    return false;
}

MakeDialog::MakeDialog(Glib::RefPtr<Gtk::Builder> const& builder, Glib::RefPtr<Session> const& core)
    : AdwDialogOwner(builder, "MakeDialog")
    , impl_(std::make_unique<Impl>(*this, builder, core))
{
}

MakeDialog::~MakeDialog() = default;

std::unique_ptr<MakeDialog> MakeDialog::create(Glib::RefPtr<Session> const& core)
{
    auto const builder = Gtk::Builder::create_from_resource(gtr_get_full_resource_path("MakeDialog.ui"));
    return std::make_unique<MakeDialog>(builder, core);
}

MakeDialog::Impl::Impl(MakeDialog& dialog, Glib::RefPtr<Gtk::Builder> const& builder, Glib::RefPtr<Session> const& core)
    : dialog_(dialog)
    , core_(core)
    , file_radio_(gtr_get_widget<Gtk::CheckButton>(builder, "source_file_radio"))
    , file_chooser_(gtr_get_widget_derived<PathButton>(builder, "source_file_button"))
    , folder_radio_(gtr_get_widget<Gtk::CheckButton>(builder, "source_folder_radio"))
    , folder_chooser_(gtr_get_widget_derived<PathButton>(builder, "source_folder_button"))
    , source_group_(ADW_PREFERENCES_GROUP(gtr_get_gobject(builder, "source_group")))
    , piece_size_row_(ADW_ACTION_ROW(gtr_get_gobject(builder, "piece_size_row")))
    , piece_size_scale_(gtr_get_widget<Gtk::Scale>(builder, "piece_size_scale"))
    , destination_chooser_(gtr_get_widget_derived<PathButton>(builder, "destination_button"))
    , comment_entry_(ADW_ENTRY_ROW(gtr_get_gobject(builder, "comment_entry")))
    , private_check_(ADW_SWITCH_ROW(gtr_get_gobject(builder, "private_check")))
    , source_entry_(ADW_ENTRY_ROW(gtr_get_gobject(builder, "source_entry")))
    , create_button_(gtr_get_widget<Gtk::Button>(builder, "create_button"))
    , header_bar_(gtr_get_widget<Gtk::Widget>(builder, "header_bar"))
    , stack_(gtr_get_widget<Gtk::Stack>(builder, "main_stack"))
    , announce_text_buffer_(gtr_get_widget<Gtk::TextView>(builder, "trackers_view")->get_buffer())
    , progress_page_(ADW_STATUS_PAGE(gtr_get_gobject(builder, "progress_page")))
    , progress_bar_(gtr_get_widget<Gtk::ProgressBar>(builder, "progress_bar"))
    , progress_cancel_button_(gtr_get_widget<Gtk::Button>(builder, "progress_cancel_button"))
    , progress_close_button_(gtr_get_widget<Gtk::Button>(builder, "progress_close_button"))
    , progress_add_button_(gtr_get_widget<Gtk::Button>(builder, "progress_add_button"))
{
    gtr_get_widget<Gtk::Button>(builder, "close_button")->signal_clicked().connect([this]() { dialog_.close(); });
    create_button_->signal_clicked().connect([this]() { onCreate(); });

    progress_cancel_button_->signal_clicked().connect(
        [this]()
        {
            cancelChecksums();
            showForm();
        });
    progress_close_button_->signal_clicked().connect(
        [this]()
        {
            if (success_)
            {
                dialog_.close();
            }
            else
            {
                showForm();
            }
        });
    progress_add_button_->signal_clicked().connect(
        [this]()
        {
            addTorrent();
            dialog_.close();
        });

    destination_chooser_->set_filename(Glib::get_user_special_dir(Glib::UserDirectory::DESKTOP));

    folder_radio_->signal_toggled().connect([this]() { onSourceToggled(folder_radio_, folder_chooser_); });
    folder_chooser_->signal_selection_changed().connect([this]() { onChooserChosen(folder_chooser_); });

    file_radio_->signal_toggled().connect([this]() { onSourceToggled(file_radio_, file_chooser_); });
    file_chooser_->signal_selection_changed().connect([this]() { onChooserChosen(file_chooser_); });

    piece_size_scale_->signal_value_changed().connect([this]() { onPieceSizeUpdated(); });

    auto drop_controller = Gtk::DropTarget::create(GDK_TYPE_FILE_LIST, Gdk::DragAction::COPY);
    drop_controller->signal_drop().connect(sigc::mem_fun(*this, &Impl::on_drag_data_received), false);
    dialog_.widget().add_controller(drop_controller);
}

// Closing the dialog mid-build stops the checksum thread before the builder it reads is destroyed.
MakeDialog::Impl::~Impl()
{
    progress_tag_.disconnect();
    cancelChecksums();
}

void MakeDialog::Impl::onPieceSizeUpdated()
{
    if (builder_)
    {
        builder_->set_piece_size(static_cast<uint32_t>(std::pow(2, piece_size_scale_->get_value())));
        updatePiecesLabel();
    }
}
