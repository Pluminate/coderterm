#pragma once
#include <QCheckBox>
#include <QDialog>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <cstdint>
#include <functional>
#include <memory>

class CommitDialog : public QDialog {
    Q_OBJECT
public:
    explicit CommitDialog(const QString &cwd, QWidget *parent = nullptr,
                          std::function<void()> onCommitted = {});

signals:
    void committed();

private:
    struct PendingCommit;

    void refreshFiles();
    void generateAiMessage();
    void doCommit(bool push);

    QString m_cwd;
    std::function<void()> m_onCommitted;
    QListWidget *m_fileList = nullptr;
    QPlainTextEdit *m_msgEdit = nullptr;
    QPushButton *m_aiBtn = nullptr;
    QCheckBox *m_pullFirstCheck = nullptr;
    QCheckBox *m_bgCheck = nullptr;
    QPushButton *m_commitBtn = nullptr;
    QPushButton *m_pushBtn = nullptr; // commit, then push
    QLabel *m_statusLabel = nullptr;
    bool m_generatingAi = false;
    bool m_committing = false;
    uint64_t m_refreshGen = 0;
    std::shared_ptr<PendingCommit> m_pendingCommit;
};
