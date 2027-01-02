#include "CommitDialog.h"
#include "Busy.h"
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include "TerminalPane.h"
#include "MainWindow.h"
#include <QtConcurrent>
#include <QVBoxLayout>
#include "CoreBridge.h"
#include "DiffViewerDialog.h"
#include "MenuStyle.h"

struct CommitDialog::PendingCommit {
    bool active = false;
    bool push = false;
    bool pullFirst = false;
    QString cwd;
    QString filesJson;
    std::function<void()> onCommitted;
    QPointer<QWidget> host;
};

namespace {
void runCommitAsync(QPointer<CommitDialog> self,
                    QPointer<QWidget> host,
                    std::function<void()> onCommitted,
                    const QString &cwd,
                    const QString &filesJson,
                    const QString &msg,
                    bool push,
                    bool pullFirst,
                    std::function<void(const QJsonObject &)> onFinishedOnDialog) {
    (void)QtConcurrent::run([self, host, onCommitted = std::move(onCommitted), cwd, filesJson, msg, push, pullFirst, onFinishedOnDialog = std::move(onFinishedOnDialog)] {
        const auto res = CoreBridge::git::commit(cwd, filesJson, msg, push, pullFirst).toObject();
        QMetaObject::invokeMethod(qApp, [self, host, onCommitted, res, onFinishedOnDialog] {
            if (self) {
                onFinishedOnDialog(res);
            } else {
                if (res.value(QStringLiteral("success")).toBool()) {
                    if (res.contains(QStringLiteral("pushError"))) {
                        QMessageBox::warning(host, QStringLiteral("Commit Succeeded, Push Failed"), res.value(QStringLiteral("pushError")).toString());
                    }
                    if (onCommitted) onCommitted();
                } else {
                    QMessageBox::critical(host, QStringLiteral("Commit Error"), res.value(QStringLiteral("error")).toString());
                }
            }
        });
    });
}
} // namespace

CommitDialog::CommitDialog(const QString &cwd, QWidget *parent,
                           std::function<void()> onCommitted)
    : QDialog(parent), m_cwd(cwd), m_onCommitted(std::move(onCommitted)) {
    setWindowTitle(QStringLiteral("Git Commit"));
    resize(650, 480);
    setStyleSheet(QStringLiteral(
        "QDialog { background-color: #0d1117; color: #c9d1d9; }"
        "QLabel { color: #8b949e; font-size: 12px; }"
        "QListWidget { background-color: #161b22; color: #c9d1d9; border: 1px solid #30363d; border-radius: 4px; padding: 4px; }"
        "QPlainTextEdit { background-color: #161b22; color: #c9d1d9; border: 1px solid #30363d; border-radius: 4px; padding: 6px; font-size: 13px; }"
        "QPlainTextEdit:focus { border-color: #58a6ff; }"
        "QCheckBox { color: #c9d1d9; font-size: 12px; spacing: 6px; }"
        "QPushButton { background-color: #21262d; color: #c9d1d9; border: 1px solid #30363d; border-radius: 4px; padding: 6px 14px; font-size: 12px; font-weight: 500; }"
        "QPushButton:hover { background-color: #30363d; }"
        "QPushButton#commitBtn { background-color: #238636; color: #ffffff; border: 1px solid #2ea043; font-weight: bold; }"
        "QPushButton#commitBtn:hover { background-color: #2ea043; }"
        "QPushButton#commitOnlyBtn { border-color: #2ea043; font-weight: bold; }"
        "QPushButton#aiBtn { color: #f1c40f; border-color: #856404; }"
    ));

    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(16, 14, 16, 14);
    rootLayout->setSpacing(10);

    auto *fileHeader = new QHBoxLayout();
    fileHeader->addWidget(new QLabel(QStringLiteral("Select files to commit:"), this));
    fileHeader->addStretch();

    auto *selectAllBtn = new QPushButton(QStringLiteral("Select All"), this);
    connect(selectAllBtn, &QPushButton::clicked, this, [this] {
        for (int i = 0; i < m_fileList->count(); ++i) {
            m_fileList->item(i)->setCheckState(Qt::Checked);
        }
    });
    fileHeader->addWidget(selectAllBtn);
    rootLayout->addLayout(fileHeader);

    m_fileList = new QListWidget(this);
    connect(m_fileList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
        const QString f = item->data(Qt::UserRole).toString();
        if (!f.isEmpty()) {
            auto *dlg = new DiffViewerDialog(m_cwd, f, this);
            dlg->setAttribute(Qt::WA_DeleteOnClose);
            connect(dlg, &QDialog::finished, this, [this] { refreshFiles(); });
            dlg->open();
        }
    });
    rootLayout->addWidget(m_fileList, 1);

    auto *msgHeader = new QHBoxLayout();
    msgHeader->addWidget(new QLabel(QStringLiteral("Commit Message:"), this));
    msgHeader->addStretch();

    m_aiBtn = new QPushButton(QStringLiteral("Generate with AI"), this);
    m_aiBtn->setIcon(MenuStyle::makeIcon(MenuIcons::kSparkle, true, "#ffffff"));
    m_aiBtn->setIconSize(QSize(14, 14));
    m_aiBtn->setObjectName(QStringLiteral("aiBtn"));
    connect(m_aiBtn, &QPushButton::clicked, this, &CommitDialog::generateAiMessage);
    msgHeader->addWidget(m_aiBtn);
    rootLayout->addLayout(msgHeader);

    m_msgEdit = new QPlainTextEdit(this);
    m_msgEdit->setPlaceholderText(QStringLiteral("Write a clear, concise commit message (or use AI)…"));
    m_msgEdit->setFixedHeight(70);
    rootLayout->addWidget(m_msgEdit);

    auto *optRow = new QHBoxLayout();
    optRow->setSpacing(10);
    m_pullFirstCheck = new QCheckBox(QStringLiteral("Pull first"), this);
    optRow->addWidget(m_pullFirstCheck);

    optRow->addSpacing(6);
    m_bgCheck = new QCheckBox(QStringLiteral("Run in background"), this);
    m_bgCheck->setToolTip(QStringLiteral("Close dialog and run Commit / Push in the background"));
    connect(m_bgCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (checked && m_committing) {
            accept();
        }
    });
    optRow->addWidget(m_bgCheck);

    optRow->addStretch();

    m_commitBtn = new QPushButton(QStringLiteral("Commit"), this);
    m_commitBtn->setObjectName(QStringLiteral("commitOnlyBtn"));
    connect(m_commitBtn, &QPushButton::clicked, this, [this] { doCommit(false); });
    optRow->addWidget(m_commitBtn);

    m_pushBtn = new QPushButton(QStringLiteral("Commit && Push"), this);
    m_pushBtn->setObjectName(QStringLiteral("commitBtn"));
    connect(m_pushBtn, &QPushButton::clicked, this, [this] { doCommit(true); });
    optRow->addWidget(m_pushBtn);

    auto *cancelBtn = new QPushButton(QStringLiteral("Cancel"), this);
    connect(cancelBtn, &QPushButton::clicked, this, [this] {
        if (m_pendingCommit) m_pendingCommit->active = false;
        reject();
    });
    optRow->addWidget(cancelBtn);

    rootLayout->addLayout(optRow);

    m_statusLabel = new QLabel(this);
    m_statusLabel->setVisible(false);
    rootLayout->addWidget(m_statusLabel);

    refreshFiles();
}

void CommitDialog::refreshFiles() {
    const uint64_t gen = ++m_refreshGen;
    m_statusLabel->setText(QStringLiteral("Loading changed files…"));
    m_statusLabel->setVisible(true);

    const QString cwd = m_cwd;
    QPointer<CommitDialog> self = this;
    (void)QtConcurrent::run([self, gen, cwd] {
        const auto filesVal = CoreBridge::git::changedFiles(cwd);
        QMetaObject::invokeMethod(qApp, [self, gen, filesVal] {
            if (!self || self->m_refreshGen != gen) return;
            self->m_statusLabel->setVisible(false);
            self->m_fileList->clear();
            if (!filesVal.isArray()) return;

            for (const auto &item : filesVal.toArray()) {
                const auto obj = item.toObject();
                const QString status = obj.value(QStringLiteral("status")).toString();
                const QString file = obj.value(QStringLiteral("file")).toString();

                auto *listItem = new QListWidgetItem(QStringLiteral("[%1]  %2").arg(status, file), self->m_fileList);
                listItem->setFlags(listItem->flags() | Qt::ItemIsUserCheckable);
                listItem->setCheckState(Qt::Checked);
                listItem->setData(Qt::UserRole, file);

                if (status == QStringLiteral("M")) {
                    listItem->setForeground(QColor(0xf3, 0x9c, 0x12));
                } else if (status == QStringLiteral("A")) {
                    listItem->setForeground(QColor(0x2e, 0xcc, 0x71));
                } else if (status == QStringLiteral("D")) {
                    listItem->setForeground(QColor(0xe7, 0x4c, 0x3c));
                } else {
                    listItem->setForeground(QColor(0x94, 0xa3, 0xb8));
                }
            }
        });
    });
}

void CommitDialog::generateAiMessage() {
    QStringList files;
    for (int i = 0; i < m_fileList->count(); ++i) {
        auto *item = m_fileList->item(i);
        if (item->checkState() == Qt::Checked) {
            files << item->data(Qt::UserRole).toString();
        }
    }
    if (files.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("AI Commit"), QStringLiteral("Please select at least one file."));
        return;
    }

    const auto readToken = [] {
        return CoreBridge::settings().toObject().value(QStringLiteral("geminiToken")).toString().trimmed();
    };
    QString token = readToken();
    if (token.isEmpty() && !CoreBridge::hasAskAgents()) {
        QMessageBox box(QMessageBox::Warning, QStringLiteral("AI Commit"),
                        QStringLiteral("Gemini API key is not configured and askagents CLI was not found."), QMessageBox::Cancel, this);
        auto *openBtn = box.addButton(QStringLiteral("Open Settings"), QMessageBox::AcceptRole);
        box.setDefaultButton(openBtn);
        box.exec();
        if (box.clickedButton() != openBtn) return;
        auto *mainWindow = parentWidget() ? qobject_cast<MainWindow *>(parentWidget()->window()) : nullptr;
        if (!mainWindow) return;
        mainWindow->openSettings();
        token = readToken();
        if (token.isEmpty() && !CoreBridge::hasAskAgents()) return;
    }

    m_generatingAi = true;
    m_aiBtn->setEnabled(false);
    Busy::set(m_aiBtn, true, QColor(0xf1, 0xc4, 0x0f));

    const QString cwd = m_cwd;
    const QString filesJson = QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(files)).toJson(QJsonDocument::Compact));
    auto pending = std::make_shared<PendingCommit>();
    m_pendingCommit = pending;

    QPointer<CommitDialog> self = this;
    (void)QtConcurrent::run([self, pending, token, cwd, filesJson] {
        const auto res = CoreBridge::generateCommitMessage(token, cwd, filesJson).toObject();
        QMetaObject::invokeMethod(qApp, [self, pending, res] {
            if (self) {
                self->m_generatingAi = false;
                self->m_aiBtn->setEnabled(true);
                Busy::set(self->m_aiBtn, false);
            }

            if (res.value(QStringLiteral("success")).toBool()) {
                const QString msg = res.value(QStringLiteral("message")).toString().trimmed();
                if (self) {
                    self->m_msgEdit->setPlainText(msg);
                }
                if (pending->active) {
                    pending->active = false;
                    if (msg.isEmpty()) {
                        if (self) {
                            self->m_committing = false;
                            for (QPushButton *button : {self->m_commitBtn, self->m_pushBtn}) {
                                button->setEnabled(true);
                                Busy::set(button, false);
                            }
                            QMessageBox::warning(self, QStringLiteral("AI Commit"), QStringLiteral("Generated commit message was empty."));
                        } else {
                            QMessageBox::warning(pending->host, QStringLiteral("AI Commit"), QStringLiteral("Generated commit message was empty."));
                        }
                        return;
                    }
                    runCommitAsync(
                        self, pending->host, pending->onCommitted,
                        pending->cwd, pending->filesJson, msg,
                        pending->push, pending->pullFirst,
                        [self](const QJsonObject &commitRes) {
                            self->m_committing = false;
                            for (QPushButton *button : {self->m_commitBtn, self->m_pushBtn}) {
                                button->setEnabled(true);
                                Busy::set(button, false);
                            }
                            if (commitRes.value(QStringLiteral("success")).toBool()) {
                                if (commitRes.contains(QStringLiteral("pushError"))) {
                                    QMessageBox::warning(self, QStringLiteral("Commit Succeeded, Push Failed"), commitRes.value(QStringLiteral("pushError")).toString());
                                }
                                emit self->committed();
                                if (self->m_onCommitted) self->m_onCommitted();
                                self->accept();
                            } else {
                                QMessageBox::critical(self, QStringLiteral("Commit Error"), commitRes.value(QStringLiteral("error")).toString());
                            }
                        });
                }
            } else {
                const QString err = res.value(QStringLiteral("error")).toString();
                if (self) {
                    if (pending->active) {
                        pending->active = false;
                        self->m_committing = false;
                        for (QPushButton *button : {self->m_commitBtn, self->m_pushBtn}) {
                            button->setEnabled(true);
                            Busy::set(button, false);
                        }
                    }
                    QMessageBox::warning(self, QStringLiteral("AI Commit"), err);
                } else if (pending->active) {
                    pending->active = false;
                    QMessageBox::warning(pending->host, QStringLiteral("AI Commit"), err);
                }
            }
        });
    });
}

void CommitDialog::doCommit(bool push) {
    QStringList files;
    for (int i = 0; i < m_fileList->count(); ++i) {
        auto *item = m_fileList->item(i);
        if (item->checkState() == Qt::Checked) {
            files << item->data(Qt::UserRole).toString();
        }
    }
    if (files.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Commit"), QStringLiteral("Please select at least one file to commit."));
        return;
    }

    const QString cwd = m_cwd;
    const QString filesJson = QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(files)).toJson(QJsonDocument::Compact));
    const bool pullFirst = m_pullFirstCheck->isChecked();
    const bool runInBg = m_bgCheck->isChecked();
    auto onCommitted = m_onCommitted;
    QPointer<QWidget> host = parentWidget() ? parentWidget()->window() : nullptr;

    const QString msg = m_msgEdit->toPlainText().trimmed();
    if (msg.isEmpty()) {
        if (m_generatingAi && m_pendingCommit) {
            m_pendingCommit->active = true;
            m_pendingCommit->push = push;
            m_pendingCommit->pullFirst = pullFirst;
            m_pendingCommit->cwd = cwd;
            m_pendingCommit->filesJson = filesJson;
            m_pendingCommit->onCommitted = onCommitted;
            m_pendingCommit->host = host;

            m_committing = true;
            if (runInBg) {
                accept();
            } else {
                QPushButton *pressed = push ? m_pushBtn : m_commitBtn;
                for (QPushButton *button : {m_commitBtn, m_pushBtn}) button->setEnabled(false);
                Busy::set(pressed, true, Qt::white);
            }
            return;
        }
        QMessageBox::information(this, QStringLiteral("Commit"), QStringLiteral("Please enter a commit message."));
        return;
    }

    m_committing = true;
    QPushButton *pressed = push ? m_pushBtn : m_commitBtn;
    if (!runInBg) {
        for (QPushButton *button : {m_commitBtn, m_pushBtn}) button->setEnabled(false);
        Busy::set(pressed, true, Qt::white);
    }

    QPointer<CommitDialog> self = this;
    runCommitAsync(
        self, host, std::move(onCommitted), cwd, filesJson, msg, push, pullFirst,
        [self, pressed](const QJsonObject &res) {
            self->m_committing = false;
            for (QPushButton *button : {self->m_commitBtn, self->m_pushBtn}) button->setEnabled(true);
            Busy::set(pressed, false);

            if (res.value(QStringLiteral("success")).toBool()) {
                if (res.contains(QStringLiteral("pushError"))) {
                    QMessageBox::warning(self, QStringLiteral("Commit Succeeded, Push Failed"), res.value(QStringLiteral("pushError")).toString());
                }
                emit self->committed();
                if (self->m_onCommitted) self->m_onCommitted();
                self->accept();
            } else {
                QMessageBox::critical(self, QStringLiteral("Commit Error"), res.value(QStringLiteral("error")).toString());
            }
        });

    if (runInBg) {
        accept();
    }
}
