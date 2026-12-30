#pragma once

#include <QStringList>

#include <functional>

class QWidget;

/// Accepts one file with one of the extensions (".wim") on a widget.
void acceptFileDrops(QWidget *target, const QStringList &extensions, std::function<void(const QString &)> dropped, std::function<bool()> canDrop = {});
