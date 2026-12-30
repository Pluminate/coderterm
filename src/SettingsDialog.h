#pragma once
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QLineEdit>

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    explicit SettingsDialog(QWidget *parent = nullptr);

    void save();

private:
    QComboBox *m_themeCombo = nullptr;
    QComboBox *m_fontCombo = nullptr;
    QComboBox *m_sizeCombo = nullptr;
    QLineEdit *m_hotkeyEdit = nullptr;
    QLineEdit *m_rerunEdit = nullptr;
    QLineEdit *m_runEdit = nullptr;
    QLineEdit *m_geminiEdit = nullptr;
    QCheckBox *m_confirmQuitCheck = nullptr;
    QCheckBox *m_excludeDangerousCheck = nullptr;
    QCheckBox *m_suggestionsCheck = nullptr;
    QCheckBox *m_notifyEndCheck = nullptr;
    QLineEdit *m_notifyThresholdEdit = nullptr;
    QCheckBox *m_restoreSessionCheck = nullptr;
};
