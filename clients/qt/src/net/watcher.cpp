#include "watcher.h"

#include "api.h"

#include <QNetworkInformation>

using namespace Qt::StringLiterals;

namespace
{
constexpr int WaitSeconds = 15;
constexpr int GraceSeconds = 8;
constexpr int RetrySeconds[] = {2, 3, 5, 10, 15};
}

ServerWatcher::ServerWatcher(RestClient &client, QObject *parent)
    : QObject(parent)
    , m_client(client)
    , m_pollSeconds(WaitSeconds)
{
    if (QNetworkInformation::loadBackendByFeatures(QNetworkInformation::Feature::Reachability))
        connect(QNetworkInformation::instance(), &QNetworkInformation::reachabilityChanged, this, &ServerWatcher::checkNow);
}

ServerWatcher::~ServerWatcher()
{
    wake();
}

void ServerWatcher::setPolling(int seconds, bool always)
{
    const bool sooner = m_hasChanges ? always && !m_alwaysPoll : seconds < m_pollSeconds;
    m_pollSeconds = seconds;
    m_alwaysPoll = always;
    if (sooner && !m_lost)
        wake();
}

void ServerWatcher::checkNow()
{
    m_checkNow = true;
    wake();
}

void ServerWatcher::wake()
{
    m_wake.cancel();
}

Task<bool> ServerWatcher::pause(int seconds)
{
    m_wake = CancelToken();
    try {
        co_await delay(seconds * 1000, m_wake);
    } catch (const Cancelled &) {
        co_return false;
    }
    co_return true;
}

Task<> ServerWatcher::run()
{
    int failures = 0;
    for (;;) {
        const bool quick = m_checkNow || failures > 0;
        m_checkNow = false;
        if (!m_hasChanges && !quick && !co_await pause(m_pollSeconds))
            continue;

        m_wake = CancelToken();
        Json answer;
        int failureStatus = -1;
        bool woken = false;
        try {
            if (m_hasChanges) {
                const int seconds = quick ? 0 : m_alwaysPoll ? m_pollSeconds : WaitSeconds;
                const QString path = u"api/changes"_s + Api::query({{"since", m_token}, {"wait", QString::number(seconds)}});
                const QJsonValue value = co_await m_client.request("GET", path, QJsonValue::Undefined, (seconds + GraceSeconds) * 1000, m_wake);
                answer = value.toObject();
            } else {
                co_await m_client.request("GET", u"api/auth/me"_s, QJsonValue::Undefined, RestClient::DefaultTimeout, m_wake);
            }
        } catch (const Cancelled &) {
            woken = true;
        } catch (const ApiError &e) {
            failureStatus = e.status();
        } catch (const std::exception &) {
            failureStatus = 0;
        }
        if (woken)
            continue;

        if (failureStatus >= 0) {
            if (failureStatus == 404 && m_hasChanges) {
                // An older server: only ask whether it is still there.
                m_hasChanges = false;
                continue;
            }
            ++failures;
            if (failures >= 2) {
                if (failureStatus == 401 || failureStatus == 403) {
                    Q_EMIT sessionEnded();
                    co_return;
                }
                m_lost = true;
                Q_EMIT connectionLost();
            }
            co_await pause(failures < 2 ? 1 : RetrySeconds[std::min<size_t>(size_t(failures) - 2, std::size(RetrySeconds) - 1)]);
            continue;
        }

        failures = 0;
        if (m_lost) {
            m_lost = false;
            m_hasChanges = true;
            Q_EMIT connectionRestored();
        }
        if (!has(answer, "token")) {
            if (!quick)
                Q_EMIT polled();
            continue;
        }
        const bool first = m_token.isEmpty();
        m_token = str(answer, "token");
        if (first)
            continue;
        const QStringList topics = strs(answer, "changed");
        if (flag(answer, "all"))
            Q_EMIT changed({});
        else if (!topics.isEmpty())
            Q_EMIT changed(topics);
        else if (m_alwaysPoll && !quick)
            Q_EMIT polled();
    }
}
