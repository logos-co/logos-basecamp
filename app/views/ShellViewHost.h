#pragma once
// Basecamp's `Host` services for one view (QML surface design §3.1, §3.8; step 1):
// - the in-front rule: pickFile and saveFile (and the prompt form, §3.9) answer NOT_ACTIVE unless
//   the view's tab is in front, and BUSY while one of the same kind is open. The shell decides both,
//   in both modes: in process the view's ViewContext calls this directly; out of process the view
//   host's control frames reach it through the surface, and nothing the view host says about being
//   in front is taken;
// - the dialogs open over the view's own window, never blocking (a cancel is CANCELLED);
// - a picked file goes to the app's view instance as a read file (G974); the view gets its id;
// - a save target is a new file beside the chosen one, `.<name>.logos-basecamp-save-<12 hex>`,
//   created owner-only in one call (O_EXCL, 0600, never an fchmod), recorded in the shell's own state
//   before it is opened, and passed as a write file (relay-write-frame draft 2, G1051). On SAVED the
//   shell closes the write id and waits for `file_closed`, checks the new file is still its own,
//   syncs it, renames it over the chosen file and syncs the folder. Every other end removes it, and
//   a start removes what a crash left (SaveRecords);
// - nothing waits on the app's view instance on the window's thread (Fable's QML step-1 review, Q7):
//   a file passed, a new file passed and the commit's close wait on a worker, and the answer comes
//   back on the window's thread; other closes are not waited for. A pick or a save stays BUSY until
//   the instance answers;
// - images go through the sandbox's provider (SandboxImages), in process.
#include <logos/qt/view/host.hpp>

#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <functional>
#include <map>
#include <memory>

class QWidget;
namespace lcn::qt::sandbox { class SandboxImages; }

namespace logos::lcn {
class ViewConnection;
}

namespace logos::views {

// The dialogs, which tests replace. `chosen` gets the path, or an empty one when the person cancelled.
// `typed` gets the values (the caller of `typed` wipes them after it returns), or null on a cancel.
// Each returns how to close the dialog it opened (Q5): as a cancel, so `chosen` gets an empty path and
// `typed` null; nothing once it has answered. It may be empty (a dialog that has already answered).
struct ShellFileDialogs {
    using Chosen = std::function<void(const QString& path)>;
    using Typed = std::function<void(logos::qt::view::SecretValues* values)>;
    using Close = std::function<void()>;
    std::function<Close(QWidget* parent, const logos::qt::view::PickRequest&, Chosen)> pick;
    std::function<Close(QWidget* parent, const logos::qt::view::SaveRequest&, Chosen)> save;
    // The shell-drawn sheet (ShellPromptDialog); `appLabel` is the shell's own name for the app.
    std::function<Close(QWidget* parent, const QString& appLabel, const logos::qt::view::PromptRequest&, Typed)> prompt;

    // QFileDialog, window-modal over `parent`'s window, opened with open() (no nested event loop).
    static ShellFileDialogs platform();
    // The filter text the shell builds, one "Name (*.a *.b)" per filter. A name keeps no character the
    // dialog reads as a pattern list or a separator; the patterns were checked by `Host`.
    static QStringList nameFilters(const QList<logos::qt::view::FileFilter>& filters);
};

// The new files of saves not yet committed, by path, in the shell's own state: recorded before each
// open, forgotten after the rename or the removal. At the next start cleanupAtStart() removes each one
// that still is the shell's: its name has the pattern, it is a regular file, it has one link.
class SaveRecords {
public:
    explicit SaveRecords(QString stateFile);

    bool add(const QString& path);
    void remove(const QString& path);
    QStringList recorded() const;
    // Returns the paths it removed; forgets every record.
    QStringList cleanupAtStart();

    static bool isSaveFileName(const QString& fileName);

    // The records of this Basecamp (its session directory), set once at start; null before.
    static SaveRecords* shared();
    static void setShared(SaveRecords* records);

private:
    bool store(const QStringList& paths) const;

    QString m_file;
};

struct ViewCloses;

class ShellViewHost final : public QObject, public logos::qt::view::HostServices {
    Q_OBJECT

public:
    // `connection`: the app's view instance, which files go to. `records`: where the new files of
    // saves are recorded; null refuses saves (UNAVAILABLE).
    ShellViewHost(QString appName, std::shared_ptr<logos::lcn::ViewConnection> connection, SaveRecords* records,
                  ShellFileDialogs dialogs = ShellFileDialogs::platform(), QObject* parent = nullptr);
    // Closes the view's open dialogs (their answers go nowhere) and aborts every save not committed.
    ~ShellViewHost() override;

    const QString& appName() const { return m_appName; }
    // The window dialogs open over: the view's own widget.
    void setDialogParent(QWidget* widget);
    // In process: the view engine's images.
    void setImages(::lcn::qt::sandbox::SandboxImages* images);
    // Whether the view's tab is in front, as the shell's workspace says. Leaving the front closes the
    // view's open dialogs, as cancelled (Q5): a file dialog does not name the app.
    void setActive(bool active);
    bool isActive() const { return m_active; }

    void pickFile(const logos::qt::view::PickRequest& request, PickDone done) override;
    void saveFile(const logos::qt::view::SaveRequest& request, SaveDone done) override;
    void commitSave(std::uint64_t id, CommitDone done) override;
    void abortSave(std::uint64_t id) override;
    void closeFile(std::uint64_t id) override;
    void prompt(const logos::qt::view::PromptRequest& request, PromptDone done) override;
    QString imageSource(const QString& dataUrl) override;
    void releaseImage(const QString& source) override;

    // The new file of the save in progress for `id`; empty when there is none (tests).
    QString pendingSavePath(std::uint64_t id) const;

    // The shapes §3.8 allows, checked again by the shell in both modes (a view host out of process is
    // not trusted to have checked): the reason a request is INVALID_PARAMS, or empty.
    static QString checkPick(const logos::qt::view::PickRequest& request);
    static QString checkSave(const logos::qt::view::SaveRequest& request);

signals:
    void activeChanged(bool active);

private:
    struct Save {
        int fd = -1;
        QString tempPath;
        QString chosenPath;
        // A commit is under way off the window's thread: the descriptor and the new file are its own.
        bool committing = false;
    };
    // Ends a save: removes the new file if it is still the shell's, closes the descriptor, forgets the
    // record, and has the instance close the write id without waiting for it (Q7). A save being
    // committed is left to its commit.
    void dropSave(std::uint64_t id);
    // Closes every open dialog of the view, as cancelled.
    void closeDialogs();

    QString m_appName;
    std::shared_ptr<logos::lcn::ViewConnection> m_connection;
    // The view's closes on its instance, one at a time (V5); kept by the pool's work after the view.
    std::shared_ptr<ViewCloses> m_closes;
    SaveRecords* m_records = nullptr;
    ShellFileDialogs m_dialogs;
    QPointer<QWidget> m_dialogParent;
    QPointer<::lcn::qt::sandbox::SandboxImages> m_images;
    bool m_active = false;
    bool m_picking = false;
    bool m_saving = false;
    bool m_prompting = false;
    // How to close each open dialog (Q5); empty when none is open.
    ShellFileDialogs::Close m_closePick;
    ShellFileDialogs::Close m_closeSave;
    ShellFileDialogs::Close m_closePrompt;
    std::map<std::uint64_t, Save> m_saves;
    // Set false in the destructor: a dialog that ends later answers nobody.
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
};

}  // namespace logos::views
