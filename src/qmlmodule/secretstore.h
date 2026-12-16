#pragma once
#include <QString>

// Mural: secrets in the desktop's keyring (KDE Wallet, GNOME Keyring, KeePassXC...) through the
// freedesktop Secret Service D-Bus API. Never asks for a password: when the keyring is missing,
// locked or would need a prompt, calls report failure and the caller keeps its own storage.
namespace SecretStore
{
// The keyring answers and its default collection is open.
bool available();
// The secret stored under `name` (empty when there is none). `ok` is false when the keyring
// could not be asked.
QString read(const QString &name, bool *ok = nullptr);
// Stores `value` under `name` (replacing it). False when the keyring didn't take it.
bool write(const QString &name, const QString &value);
// Removes `name`. False when the keyring could not be asked.
bool remove(const QString &name);
}
