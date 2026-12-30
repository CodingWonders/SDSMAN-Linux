// The picture of the account that is signed in. It stays on this computer.
#pragma once

#include <QPixmap>
#include <QString>

class QWidget;

namespace AccountPicture
{
/// Round picture of an account: the one the user chose, or the initials.
QPixmap round(const QString &account, int size, qreal devicePixelRatio);
bool exists(const QString &account);
void remove(const QString &account);
/// Lets the user choose and adjust a picture. False when cancelled; throws AppError.
bool choose(QWidget *parent, const QString &account);
}
