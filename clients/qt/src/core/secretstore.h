// Saved passwords, in the Secret Service of the desktop (KWallet and GNOME Keyring implement it).
#pragma once

#include "task.h"

#include <QString>

namespace SecretStore
{
/// Whether a wallet service is there or can be started.
bool isAvailable();
/// Empty when there is no such password. The desktop may ask the user to open the wallet.
Task<QString> load(QString server, QString account);
Task<> save(QString server, QString account, QString password);
Task<> remove(QString server, QString account);
}
