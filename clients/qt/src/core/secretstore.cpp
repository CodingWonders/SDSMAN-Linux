#include "secretstore.h"

#include "error.h"
#include "localizer.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>

using namespace Qt::StringLiterals;

/// The structure (oayays) of the Secret Service API.
struct SecretValue {
    QDBusObjectPath session;
    QByteArray parameters;
    QByteArray value;
    QString contentType;
};
Q_DECLARE_METATYPE(SecretValue)

static QDBusArgument &operator<<(QDBusArgument &argument, const SecretValue &secret)
{
    argument.beginStructure();
    argument << secret.session << secret.parameters << secret.value << secret.contentType;
    argument.endStructure();
    return argument;
}

static const QDBusArgument &operator>>(const QDBusArgument &argument, SecretValue &secret)
{
    argument.beginStructure();
    argument >> secret.session >> secret.parameters >> secret.value >> secret.contentType;
    argument.endStructure();
    return argument;
}

using StringMap = QMap<QString, QString>;

namespace
{
const QString Service = u"org.freedesktop.secrets"_s;
const QString RootPath = u"/org/freedesktop/secrets"_s;
const QString ServiceInterface = u"org.freedesktop.Secret.Service"_s;
const QString CollectionInterface = u"org.freedesktop.Secret.Collection"_s;
const QString ItemInterface = u"org.freedesktop.Secret.Item"_s;
const QString SessionInterface = u"org.freedesktop.Secret.Session"_s;
const QString PromptInterface = u"org.freedesktop.Secret.Prompt"_s;

void registerTypes()
{
    static const bool once = [] {
        qDBusRegisterMetaType<SecretValue>();
        qDBusRegisterMetaType<StringMap>();
        return true;
    }();
    Q_UNUSED(once)
}

Task<QList<QVariant>> call(QString path, QString interface, QString method, QList<QVariant> arguments)
{
    QDBusMessage message = QDBusMessage::createMethodCall(Service, path, interface, method);
    message.setArguments(arguments);
    QDBusPendingCallWatcher watcher(QDBusConnection::sessionBus().asyncCall(message));
    Completion<> done;
    QObject::connect(&watcher, &QDBusPendingCallWatcher::finished, &watcher, [done] { done.complete(); });
    co_await done;
    const QDBusMessage reply = watcher.reply();
    if (reply.type() == QDBusMessage::ErrorMessage)
        throw AppError(reply.errorMessage());
    co_return reply.arguments();
}

QString pathOf(const QList<QVariant> &reply, int index)
{
    return reply.value(index).value<QDBusObjectPath>().path();
}
}

/// Receives the end of a prompt of the wallet.
class PromptWaiter : public QObject
{
    Q_OBJECT
public:
    Completion<bool> done;
public Q_SLOTS:
    void completed(bool dismissed, const QDBusVariant &) { done.complete(!dismissed); }
};

namespace
{
/// Shows the dialog the wallet asks for. "/" stands for none.
Task<> showPrompt(QString path)
{
    if (path.isEmpty() || path == "/"_L1)
        co_return;
    PromptWaiter waiter;
    QDBusConnection::sessionBus().connect(Service, path, PromptInterface, u"Completed"_s, &waiter, SLOT(completed(bool, QDBusVariant)));
    co_await call(path, PromptInterface, u"Prompt"_s, {QString()});
    if (!co_await waiter.done)
        throw Cancelled();
}

Task<> unlock(QString path)
{
    const auto reply = co_await call(RootPath, ServiceInterface, u"Unlock"_s, {QVariant::fromValue(QList<QDBusObjectPath>{QDBusObjectPath(path)})});
    co_await showPrompt(pathOf(reply, 1));
}

/// Opens a session. The password crosses the session bus, which only this user can read.
Task<QString> openSession()
{
    registerTypes();
    const auto reply = co_await call(RootPath, ServiceInterface, u"OpenSession"_s, {u"plain"_s, QVariant::fromValue(QDBusVariant(QString()))});
    co_return pathOf(reply, 1);
}

StringMap attributes(const QString &server, const QString &account)
{
    return {{u"application"_s, u"sdsman"_s}, {u"server"_s, server.toLower()}, {u"account"_s, account.toLower()}};
}

Task<QString> findItem(QString server, QString account)
{
    registerTypes();
    const auto reply = co_await call(RootPath, ServiceInterface, u"SearchItems"_s, {QVariant::fromValue(attributes(server, account))});
    const auto unlocked = qdbus_cast<QList<QDBusObjectPath>>(reply.value(0));
    if (!unlocked.isEmpty())
        co_return unlocked.first().path();
    const auto locked = qdbus_cast<QList<QDBusObjectPath>>(reply.value(1));
    if (locked.isEmpty())
        co_return QString();
    co_await unlock(locked.first().path());
    co_return locked.first().path();
}
}

bool SecretStore::isAvailable()
{
    const QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        return false;
    return bus.interface()->isServiceRegistered(Service) || bus.interface()->activatableServiceNames().value().contains(Service);
}

Task<QString> SecretStore::load(QString server, QString account)
{
    const QString item = co_await findItem(server, account);
    if (item.isEmpty())
        co_return QString();
    const QString session = co_await openSession();
    const auto reply = co_await call(item, ItemInterface, u"GetSecret"_s, {QVariant::fromValue(QDBusObjectPath(session))});
    const auto secret = qdbus_cast<SecretValue>(reply.value(0));
    co_await call(session, SessionInterface, u"Close"_s, {});
    co_return QString::fromUtf8(secret.value);
}

Task<> SecretStore::save(QString server, QString account, QString password)
{
    const QString session = co_await openSession();
    const auto alias = co_await call(RootPath, ServiceInterface, u"ReadAlias"_s, {u"default"_s});
    const QString collection = pathOf(alias, 0);
    if (collection.isEmpty() || collection == "/"_L1)
        throw AppError(Loc("LinuxSignIn")("NoWallet.Message"));
    co_await unlock(collection);

    const QVariantMap properties{
        {u"org.freedesktop.Secret.Item.Label"_s, u"SDS Manager: %1 (%2)"_s.arg(account, server)},
        {u"org.freedesktop.Secret.Item.Attributes"_s, QVariant::fromValue(attributes(server, account))},
    };
    const SecretValue secret{QDBusObjectPath(session), {}, password.toUtf8(), u"text/plain"_s};
    const auto reply = co_await call(collection, CollectionInterface, u"CreateItem"_s, {properties, QVariant::fromValue(secret), true});
    co_await showPrompt(pathOf(reply, 1));
    co_await call(session, SessionInterface, u"Close"_s, {});
}

Task<> SecretStore::remove(QString server, QString account)
{
    const QString item = co_await findItem(server, account);
    if (item.isEmpty())
        co_return;
    const auto reply = co_await call(item, ItemInterface, u"Delete"_s, {});
    co_await showPrompt(pathOf(reply, 0));
}

#include "secretstore.moc"
