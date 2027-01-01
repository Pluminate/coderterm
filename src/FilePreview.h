#pragma once
#include <QWidget>
#include <functional>
#include "CodeSearch.h"

class QLabel;
class QListWidget;
class QPushButton;
class QToolButton;
class CodeView;

// A read-only look at a place in a file, with the matches of a name above it. It sits beside a terminal or a chat.
class Title;
class FilePreview : public QWidget {
    Q_OBJECT
public:
    explicit FilePreview(bool dark, QWidget *parent = nullptr);

    void setDark(bool dark);
    void applyFont();
    // What a click gave: "path", "path:line", a file URL, or a bare file name looked up in the project.
    void openReference(const QString &reference, const QStringList &dirs);
    void openFile(const QString &path, int line = 0, int column = 1);
    // A class, function or other name: its definition when there is one, the matches to choose from otherwise.
    void lookUp(const QString &name, const QStringList &dirs);
    void showUsages();

    QString path() const { return m_path; }
    int line() const { return m_line; }

    std::function<QString()> projectDirectory;
    // Returns true if the host handled the file (e.g. image popup or external media app) instead of text preview.
    std::function<bool(const QString &path)> openMedia;

signals:
    void opened();  // there is something to show
    void closeRequested();

protected:
    void keyPressEvent(QKeyEvent *e) override; // Esc leaves the usages, then the preview

private:
    QString m_fileTitle, m_listTitle;
    void load(const QString &path, int line, int column);
    void listOpen(bool open); // the list takes the whole preview, or gives it back to the file
    void showHits(const QList<CodeSearch::Hit> &hits);
    void message(const QString &text);
    void restyle();
    void updateButtons();

    Title *m_title = nullptr;
    QLabel *m_note = nullptr;
    QPushButton *m_usages = nullptr;
    QPushButton *m_ide = nullptr;
    QToolButton *m_close = nullptr;
    QListWidget *m_hits = nullptr;
    CodeView *m_code = nullptr;
    bool m_dark = true;

    QString m_path, m_name, m_repository;
    int m_line = 0, m_column = 1;
    QString m_font; // what is applied
    int m_request = 0; // an answer to an earlier click is dropped
};
