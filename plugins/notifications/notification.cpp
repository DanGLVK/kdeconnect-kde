/**
 * SPDX-FileCopyrightText: 2013 Albert Vaca <albertvaka@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-only OR GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
 */

#include "notification.h"
#include "plugin_notifications_debug.h"

#include <KLocalizedString>
#include <KNotification>
#include <KNotificationReplyAction>
#include <QAbstractSocket>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QPixmap>
#include <QSharedPointer>
#include <QString>
#include <QtGlobal>
#include <knotifications_version.h>

#include <core/notificationserverinfo.h>

class NotificationIconDownload : public QObject
{
    Q_OBJECT

public:
    NotificationIconDownload(const QString &hash, const NetworkPacket &packet)
        : QObject()
        , m_hash(hash)
        , m_payload(packet.payload())
        , m_expectedSize(packet.payloadSize())
    {
        if (!m_payload) {
            QMetaObject::invokeMethod(
                this,
                [this] {
                    finish();
                },
                Qt::QueuedConnection);
            return;
        }

        connect(m_payload.data(), &QIODevice::readyRead, this, &NotificationIconDownload::readAvailable);
        connect(m_payload.data(), &QIODevice::readChannelFinished, this, &NotificationIconDownload::channelFinished);
        if (auto *socket = qobject_cast<QAbstractSocket *>(m_payload.data())) {
            connect(socket, &QAbstractSocket::errorOccurred, this, &NotificationIconDownload::socketError);
            connect(socket, &QAbstractSocket::disconnected, this, &NotificationIconDownload::channelFinished);
        }
        QMetaObject::invokeMethod(
            this,
            [this] {
                readAvailable();
            },
            Qt::QueuedConnection);
    }

Q_SIGNALS:
    void completed(const QString &hash, const QByteArray &data);

private:
    void readAvailable()
    {
        if (m_done || !m_payload) {
            return;
        }
        if (m_payload->bytesAvailable() > 0) {
            m_data.append(m_payload->readAll());
        }
        if (m_expectedSize >= 0 && m_data.size() >= m_expectedSize) {
            finish();
        }
    }

    void channelFinished()
    {
        if (m_done) {
            return;
        }
        readAvailable();
        if (m_done) {
            return;
        }
        if (m_expectedSize >= 0 && m_data.size() < m_expectedSize) {
            m_data.clear();
        }
        finish();
    }

    void socketError()
    {
        if (m_done) {
            return;
        }
        readAvailable();
        if (m_done) {
            return;
        }
        m_data.clear();
        finish();
    }

    void finish()
    {
        if (m_done) {
            return;
        }
        m_done = true;
        if (m_payload) {
            QObject::disconnect(m_payload.data(), nullptr, this, nullptr);
            if (m_payload->isOpen()) {
                m_payload->close();
            }
        }
        Q_EMIT completed(m_hash, m_data);
    }

    QString m_hash;
    QSharedPointer<QIODevice> m_payload;
    QByteArray m_data;
    qint64 m_expectedSize = -1;
    bool m_done = false;
};

static QHash<QString, QByteArray> &iconCache()
{
    static QHash<QString, QByteArray> cache;
    return cache;
}

static QHash<QString, NotificationIconDownload *> &iconDownloadsInProgress()
{
    static QHash<QString, NotificationIconDownload *> downloads;
    return downloads;
}

static void cacheIcon(const QString &hash, const QByteArray &data)
{
    if (data.isEmpty()) {
        return;
    }
    if (iconCache().size() >= 64) {
        iconCache().clear();
    }
    iconCache().insert(hash, data);
}

Notification::Notification(const NetworkPacket &np, const Device *device, QObject *parent)
    : QObject(parent)
    , m_device(device)
{
    update(np);
}

void Notification::dismiss()
{
    if (m_contents.dismissable) {
        Q_EMIT dismissRequested(m_internalId);
    }
}

void Notification::show()
{
    // Emitting ready() makes every D-Bus client re-read the notification, so only do it if something changed
    if (m_lastPublishedContents != m_contents) {
        m_lastPublishedContents = m_contents;
        Q_EMIT ready();
    }
    // Silent notifications don't need a KNotification, unless there's already one shown that we need to update
    if (m_notification || !m_silent) {
        updateKNotification();
    }
    if (!m_silent) {
        m_notification->sendEvent();
    }
}

void Notification::updateKNotification()
{
    if (!m_notification) {
        m_notification = new KNotification(QStringLiteral("notification"), KNotification::CloseOnTimeout, this);
        m_notification->setComponentName(QStringLiteral("kdeconnect"));
        m_notification->setHint(QStringLiteral("resident"),
                                true); // This means the notification won't be deleted automatically, but only with KNotifications 5.81
    }

    const bool supportsMarkup = NotificationServerInfo::instance().supportedHints().testFlag(NotificationServerInfo::BODY_MARKUP);

    QString ticker = m_contents.ticker;
    QString title = m_contents.title;
    QString text = isConversation() ? getConversationMessages(supportsMarkup) : m_contents.text;

    if (supportsMarkup) {
        ticker = ticker.toHtmlEscaped();
        title = title.toHtmlEscaped();
        if (!isConversation()) {
            // getConversationMessages() already produces escaped text for conversations
            text = text.toHtmlEscaped();
        }
    }

    if (NotificationServerInfo::instance().supportedHints().testFlag(NotificationServerInfo::X_KDE_DISPLAY_APPNAME)) {
        m_notification->setTitle(m_contents.title);
        m_notification->setText(text);
        m_notification->setHint(QStringLiteral("x-kde-display-appname"), m_contents.appName);
    } else {
        m_notification->setTitle(m_contents.appName);

        if (title.isEmpty() && text.isEmpty()) {
            m_notification->setText(ticker);
        } else if (m_contents.appName == m_contents.title || title.isEmpty()) {
            m_notification->setText(text);
        } else if (text.isEmpty()) {
            m_notification->setText(title);
        } else {
            m_notification->setText(title + QStringLiteral(": ") + text);
        }
    }

    m_notification->setHint(QStringLiteral("x-kde-origin-name"), m_device->name());
    // Mark this notification so sendnotifications can filter it out and not echo it back to the device
    m_notification->setHint(QStringLiteral("x-kdeconnect-source-device"), m_device->name());

    if (!m_contents.requestReplyId.isEmpty()) {
        auto replyAction = std::make_unique<KNotificationReplyAction>(i18nc("@action:button", "Reply"));

        if (isGroupConversation()) {
            replyAction->setPlaceholderText(i18nc("@info:placeholder %1 is the name of a group chat", "Reply in %1…", m_contents.groupName));
        } else {
            replyAction->setPlaceholderText(i18nc("@info:placeholder", "Reply to %1…", isConversation() ? m_contents.title : m_contents.appName));
        }

        replyAction->setFallbackBehavior(KNotificationReplyAction::FallbackBehavior::UseRegularAction);
        QObject::connect(replyAction.get(), &KNotificationReplyAction::replied, this, &Notification::replied);
        QObject::connect(replyAction.get(), &KNotificationReplyAction::activated, this, &Notification::reply);
        m_notification->setReplyAction(std::move(replyAction));
    } else {
        m_notification->setReplyAction({});
    }

    m_notification->clearActions();
    for (const QString &actionId : std::as_const(m_contents.actions)) {
        KNotificationAction *action = m_notification->addAction(actionId);

        connect(action, &KNotificationAction::activated, this, [this, actionId] {
            Q_EMIT actionTriggered(m_internalId, actionId);
        });
    }

    QPixmap icon;
    if (!m_contents.iconData.isEmpty()) {
        icon.loadFromData(m_contents.iconData);
    }
    m_notification->setPixmap(icon);
}

QString Notification::text() const
{
    return isConversation() ? getConversationMessages(false) : m_contents.text;
}

QString Notification::htmlText() const
{
    QString html = isConversation() ? getConversationMessages(true) : m_contents.text.toHtmlEscaped();
    return html.replace(QLatin1Char('\n'), QLatin1String("<br/>"));
}

QString Notification::getConversationMessages(bool supportsMarkup) const
{
    QString conversation;
    // To avoid showing the sender of the first message twice (in title and text) at the start of the conversation.
    QString prevSender = m_contents.title;

    for (const QJsonValue &messageElement : m_contents.conversation) {
        const Message message = Message::fromObject(messageElement.toObject());
        if (message.sender != prevSender) {
            if (supportsMarkup) {
                conversation.append(QStringLiteral("<b>"));
                conversation.append(message.sender.toHtmlEscaped());
                conversation.append(QStringLiteral("</b>\n"));
            } else {
                conversation.append(message.sender);
                conversation.append(QStringLiteral(":\n"));
            }

            prevSender = message.sender;
        }
        conversation.append(supportsMarkup ? message.content.toHtmlEscaped() : message.content);
        conversation.append(QLatin1Char('\n')); // The notifications spec doesn't allow <br/>
    }
    return conversation.chopped(1);
}

void Notification::reply()
{
    Q_EMIT replyRequested();
}

void Notification::sendReply(const QString &message)
{
    Q_EMIT replied(message);
}

void Notification::update(const NetworkPacket &np)
{
    m_internalId = np.get<QString>(QStringLiteral("id"));
    m_silent = np.get<bool>(QStringLiteral("silent"));

    m_contents.appName = np.get<QString>(QStringLiteral("appName"));
    m_contents.ticker = np.get<QString>(QStringLiteral("ticker"));
    m_contents.title = np.get<QString>(QStringLiteral("title"));
    m_contents.text = np.get<QString>(QStringLiteral("text"));
    m_contents.groupName = np.get<QString>(QStringLiteral("groupName"), QString());
    m_contents.dismissable = np.get<bool>(QStringLiteral("isClearable"));
    m_payloadHash = np.get<QString>(QStringLiteral("payloadHash"));
    m_contents.requestReplyId = np.get<QString>(QStringLiteral("requestReplyId"), QString());

    m_contents.conversation = np.get<QJsonArray>(QStringLiteral("conversation"), QJsonArray());
    if (!m_contents.conversation.isEmpty()) {
        m_contents.title = isGroupConversation() ? m_contents.groupName : Message::fromObject(m_contents.conversation.at(0).toObject()).sender;
    }

    m_contents.actions.clear();
    const auto actions = np.get<QJsonArray>(QStringLiteral("actions"));
    for (const QJsonValue &value : actions) {
        m_contents.actions.append(value.toString());
    }

    m_contents.iconData.clear();
    if (m_payloadHash.isEmpty()) {
        show();
        return;
    }

    if (const auto cachedIcon = iconCache().constFind(m_payloadHash); cachedIcon != iconCache().constEnd()) {
        m_contents.iconData = cachedIcon.value();
        show();
        return;
    }

    NotificationIconDownload *download = iconDownloadsInProgress().value(m_payloadHash);
    if (!download) {
        if (!np.payload()) {
            show();
            return;
        }
        download = new NotificationIconDownload(m_payloadHash, np);
        iconDownloadsInProgress().insert(m_payloadHash, download);
        connect(download, &NotificationIconDownload::completed, download, [download](const QString &hash) {
            if (iconDownloadsInProgress().value(hash) == download) {
                iconDownloadsInProgress().remove(hash);
            }
            download->deleteLater();
        });
    }

    connect(download, &NotificationIconDownload::completed, this, [this, hash = m_payloadHash](const QString &completedHash, const QByteArray &data) {
        if (m_payloadHash != completedHash) {
            return;
        }
        if (!data.isEmpty()) {
            m_contents.iconData = data;
            cacheIcon(completedHash, data);
        }
        show();
    });
}

#include "moc_notification.cpp"
#include "notification.moc"
