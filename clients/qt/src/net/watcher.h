// Live updates: asks the server for changes and watches the connection.
#pragma once

#include "restclient.h"

class ServerWatcher : public QObject
{
    Q_OBJECT
public:
    ServerWatcher(RestClient &client, QObject *parent = nullptr);
    ~ServerWatcher() override;

    void start() { spawn(run()); }
    bool isLost() const { return m_lost; }
    /// How often the page wants to be refreshed; `always` when the server does not report every change of it.
    void setPolling(int seconds, bool always);
    /// Checks the connection at once.
    void checkNow();

Q_SIGNALS:
    /// An empty list stands for everything.
    void changed(const QStringList &topics);
    void polled();
    void connectionLost();
    void connectionRestored();
    void sessionEnded();

private:
    Task<> run();
    Task<bool> pause(int seconds);
    void wake();

    RestClient &m_client;
    CancelToken m_wake;
    QString m_token;
    bool m_hasChanges = true;
    bool m_checkNow = false;
    bool m_lost = false;
    int m_pollSeconds;
    bool m_alwaysPoll = false;
};
