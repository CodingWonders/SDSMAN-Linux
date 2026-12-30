#include "session.h"

#include "core/localizer.h"

using namespace Qt::StringLiterals;

Task<std::shared_ptr<Session>> Session::signIn(Endpoint endpoint, AuthMode mode, QString userName, QString password, std::shared_ptr<CertificateTrust> trust)
{
    static constexpr Loc loc("AuthService");
    if (mode != AuthMode::Ticket) {
        if (userName.trimmed().isEmpty())
            throw AppError(loc("EnterUserName.Message"));
        if (password.isEmpty())
            throw AppError(loc("EnterPassword.Message"));
    }

    auto client = std::make_unique<RestClient>(endpoint, mode, trust);
    if (mode == AuthMode::Password) {
        // The certificate is checked before the password leaves this computer: the connection is
        // not made at all when it is not trusted.
        const Json body{{u"userName"_s, userName.trimmed()}, {u"password"_s, password}};
        co_await client->post(u"api/auth/login"_s, body);
    } else if (mode == AuthMode::Account) {
        co_await client->useAccount(userName.trimmed(), password);
    }
    const QJsonValue answer = co_await client->get(u"api/auth/me"_s);
    const Json account = answer.toObject();
    if (str(account, "name").isEmpty() || (has(account, "signedIn") && !flag(account, "signedIn")))
        throw ApiError(401, loc("ServerDidNotSignYou.Message"));
    if (!flag(account, "isReader") && !flag(account, "isAdmin")) {
        if (mode == AuthMode::Password) {
            const auto session = std::make_shared<Session>(std::move(client), account);
            co_await session->signOut();
        }
        throw ApiError(403, loc.f("NotAuthorizedManageSDSMust.Message", str(account, "name")));
    }
    co_return std::make_shared<Session>(std::move(client), account);
}

Task<> Session::signOut()
{
    if (mode() != AuthMode::Password)
        co_return;
    try {
        co_await m_client->request("POST", u"api/auth/logout"_s, QJsonValue::Undefined, 5000, {});
    } catch (const std::exception &e) {
        qWarning("Signing out failed: %s", e.what());
    }
}
