#include "secretstore.h"

#include <QDBusArgument>
#include <QEventLoop>
#include <QTimer>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusReply>
#include <QDBusVariant>
#include <QMap>
#include <QVariantMap>

// The Secret Service "secret" struct: (session, parameters, value, content type).
struct SecretStruct {
    QDBusObjectPath session;
    QByteArray parameters;
    QByteArray value;
    QString contentType;
};
Q_DECLARE_METATYPE(SecretStruct)

QDBusArgument &operator<<(QDBusArgument &a, const SecretStruct &s)
{
    a.beginStructure();
    a << s.session << s.parameters << s.value << s.contentType;
    a.endStructure();
    return a;
}
const QDBusArgument &operator>>(const QDBusArgument &a, SecretStruct &s)
{
    a.beginStructure();
    a >> s.session >> s.parameters >> s.value >> s.contentType;
    a.endStructure();
    return a;
}

typedef QMap<QString, QString> StringMap;
Q_DECLARE_METATYPE(StringMap)

class PromptWaiter : public QObject
{
    Q_OBJECT
public:
    QEventLoop loop;
    bool done = false;
    bool dismissed = true;
public Q_SLOTS:
    void completed(bool wasDismissed, const QDBusVariant &)
    {
        done = true;
        dismissed = wasDismissed;
        loop.quit();
    }
};

namespace
{
const QString kService = QStringLiteral("org.freedesktop.secrets");
const QString kPath = QStringLiteral("/org/freedesktop/secrets");
const QString kServiceIface = QStringLiteral("org.freedesktop.Secret.Service");
const QString kCollectionIface = QStringLiteral("org.freedesktop.Secret.Collection");
const QString kItemIface = QStringLiteral("org.freedesktop.Secret.Item");
const QString kPropsIface = QStringLiteral("org.freedesktop.DBus.Properties");
constexpr int kTimeout = 3000; // ms

void registerTypes()
{
    static bool done = false;
    if (done)
        return;
    done = true;
    qDBusRegisterMetaType<SecretStruct>();
    qDBusRegisterMetaType<StringMap>();
}

QDBusMessage call(const QString &path, const QString &iface, const QString &method, const QVariantList &args = {})
{
    QDBusMessage m = QDBusMessage::createMethodCall(kService, path, iface, method);
    m.setArguments(args);
    return QDBusConnection::sessionBus().call(m, QDBus::Block, kTimeout);
}

StringMap attributes(const QString &name)
{
    StringMap a;
    a.insert(QStringLiteral("application"), QStringLiteral("mural"));
    a.insert(QStringLiteral("mural-secret"), name);
    return a;
}

// The default collection when it is there and unlocked, else empty.
QString openCollection()
{
    const QDBusMessage r = call(kPath, kServiceIface, QStringLiteral("ReadAlias"), {QStringLiteral("default")});
    if (r.type() != QDBusMessage::ReplyMessage || r.arguments().isEmpty())
        return {};
    const QString col = qvariant_cast<QDBusObjectPath>(r.arguments().at(0)).path();
    if (col.isEmpty() || col == QLatin1String("/"))
        return {};
    const QDBusMessage lk = call(col, kPropsIface, QStringLiteral("Get"), {kCollectionIface, QStringLiteral("Locked")});
    if (lk.type() != QDBusMessage::ReplyMessage || lk.arguments().isEmpty())
        return {};
    if (qvariant_cast<QDBusVariant>(lk.arguments().at(0)).variant().toBool())
        return {}; // locked: unlocking would ask for a password
    return col;
}

QString openSession()
{
    const QDBusMessage r = call(kPath, kServiceIface, QStringLiteral("OpenSession"),
                                {QStringLiteral("plain"), QVariant::fromValue(QDBusVariant(QString()))});
    if (r.type() != QDBusMessage::ReplyMessage || r.arguments().size() < 2)
        return {};
    return qvariant_cast<QDBusObjectPath>(r.arguments().at(1)).path();
}

void closeSession(const QString &session)
{
    if (!session.isEmpty())
        call(session, QStringLiteral("org.freedesktop.Secret.Session"), QStringLiteral("Close"));
}

// Unlocked items stored under `name` (and, through `locked`, the locked ones); `ok` false when
// the search failed.
QList<QDBusObjectPath> findItems(const QString &name, bool *ok, QList<QDBusObjectPath> *locked = nullptr)
{
    const QDBusMessage r = call(kPath, kServiceIface, QStringLiteral("SearchItems"), {QVariant::fromValue(attributes(name))});
    *ok = r.type() == QDBusMessage::ReplyMessage && r.arguments().size() >= 2;
    if (!*ok)
        return {};
    if (locked)
        *locked = qdbus_cast<QList<QDBusObjectPath>>(r.arguments().at(1));
    return qdbus_cast<QList<QDBusObjectPath>>(r.arguments().at(0));
}

// Asks the keyring to unlock `items`, which shows its own password dialog when needed (only
// done when Mural's stored secret is actually needed). True once unlocked.
bool unlock(const QList<QDBusObjectPath> &items)
{
    const QDBusMessage r = call(kPath, kServiceIface, QStringLiteral("Unlock"), {QVariant::fromValue(items)});
    if (r.type() != QDBusMessage::ReplyMessage || r.arguments().size() < 2)
        return false;
    const QString prompt = qvariant_cast<QDBusObjectPath>(r.arguments().at(1)).path();
    if (prompt.isEmpty() || prompt == QLatin1String("/"))
        return !qdbus_cast<QList<QDBusObjectPath>>(r.arguments().at(0)).isEmpty();
    PromptWaiter w;
    QDBusConnection::sessionBus().connect(kService, prompt, QStringLiteral("org.freedesktop.Secret.Prompt"), QStringLiteral("Completed"),
                                          &w, SLOT(completed(bool, QDBusVariant)));
    call(prompt, QStringLiteral("org.freedesktop.Secret.Prompt"), QStringLiteral("Prompt"), {QString()});
    QTimer::singleShot(120000, &w.loop, &QEventLoop::quit);
    w.loop.exec();
    return w.done && !w.dismissed;
}
} // namespace

namespace SecretStore
{
bool available()
{
    registerTypes();
    return !openCollection().isEmpty();
}

QString read(const QString &name, bool *ok)
{
    registerTypes();
    bool good = false;
    QString out;
    if (openCollection().isEmpty()) {
        // a closed keyring that holds Mural's secret: open it (its own dialog), then read
        bool searched = false;
        QList<QDBusObjectPath> locked;
        const auto open = findItems(name, &searched, &locked);
        if (searched && open.isEmpty() && !locked.isEmpty())
            unlock(locked);
    }
    if (!openCollection().isEmpty()) {
        bool found = false;
        const auto items = findItems(name, &found);
        if (found && items.isEmpty()) {
            good = true; // nothing stored
        } else if (found) {
            const QString session = openSession();
            if (!session.isEmpty()) {
                const QDBusMessage r = call(items.first().path(), kItemIface, QStringLiteral("GetSecret"),
                                            {QVariant::fromValue(QDBusObjectPath(session))});
                if (r.type() == QDBusMessage::ReplyMessage && !r.arguments().isEmpty()) {
                    const SecretStruct s = qdbus_cast<SecretStruct>(r.arguments().at(0));
                    out = QString::fromUtf8(s.value);
                    good = true;
                }
                closeSession(session);
            }
        }
    }
    if (ok)
        *ok = good;
    return out;
}

bool write(const QString &name, const QString &value)
{
    registerTypes();
    const QString col = openCollection();
    if (col.isEmpty())
        return false;
    const QString session = openSession();
    if (session.isEmpty())
        return false;
    QVariantMap props;
    props.insert(QStringLiteral("org.freedesktop.Secret.Item.Label"), QStringLiteral("Mural: %1").arg(name));
    props.insert(QStringLiteral("org.freedesktop.Secret.Item.Attributes"), QVariant::fromValue(attributes(name)));
    SecretStruct s{QDBusObjectPath(session), QByteArray(), value.toUtf8(), QStringLiteral("text/plain")};
    const QDBusMessage r = call(col, kCollectionIface, QStringLiteral("CreateItem"),
                                {QVariant::fromValue(props), QVariant::fromValue(s), true});
    closeSession(session);
    if (r.type() != QDBusMessage::ReplyMessage || r.arguments().size() < 2)
        return false;
    // a prompt other than "/" means the keyring wants to ask the user; Mural doesn't
    const QString prompt = qvariant_cast<QDBusObjectPath>(r.arguments().at(1)).path();
    const QString item = qvariant_cast<QDBusObjectPath>(r.arguments().at(0)).path();
    return prompt == QLatin1String("/") && !item.isEmpty() && item != QLatin1String("/");
}

bool remove(const QString &name)
{
    registerTypes();
    if (openCollection().isEmpty())
        return false;
    bool ok = false;
    const auto items = findItems(name, &ok);
    for (const auto &it : items) {
        const QDBusMessage r = call(it.path(), kItemIface, QStringLiteral("Delete"));
        if (r.type() != QDBusMessage::ReplyMessage)
            ok = false;
    }
    return ok;
}
}

#include "secretstore.moc"
