#pragma once

#include <QFrame>

class QLabel;
class QTimer;

/// Message inside a page or a dialog. Good news goes away by itself.
class MessageBar : public QFrame
{
    Q_OBJECT
public:
    enum Kind { Info, Good, Warning, Error };

    explicit MessageBar(QWidget *parent = nullptr);
    void showMessage(const QString &text, Kind kind);
    void clear();
    QString text() const;
    Kind kind() const { return m_kind; }

private:
    Q_INVOKABLE void updateColors(); // also called by Theme
    void changeEvent(QEvent *event) override;

    QLabel *m_icon;
    QLabel *m_label;
    QTimer *m_timer;
    Kind m_kind = Info;
};
