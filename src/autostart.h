#pragma once

#include <QObject>
#include <QString>

// Issue #88: opt-in autostart, written as a plain XDG autostart entry in
// ~/.config/autostart/. Aion never edits a compositor's or session manager's own
// configuration — the file is ours, it is deleted only when it carries our marker,
// and a Hyprland hint tells users who prefer `exec-once` what to type themselves.
class Autostart : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY changed)
    Q_PROPERTY(bool supported READ supported CONSTANT)
public:
    explicit Autostart(QObject *parent = nullptr);

    // Where the entry lives; empty where autostart is not a thing Aion can write.
    static QString filePath();

    bool supported() const;
    bool enabled() const;
    bool setEnabled(bool on);

signals:
    void changed();
};
