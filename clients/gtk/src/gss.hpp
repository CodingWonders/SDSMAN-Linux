// SPDX-License-Identifier: GPL-3.0-or-later
// The client side of a Negotiate (SPNEGO) handshake: Kerberos, or NTLM where the gss-ntlmssp
// mechanism is installed. The calls can go to the network: run them on a worker thread.
#pragma once
#include <memory>
#include <optional>
#include <string>

namespace sds {

struct Credential;

class Handshake {
public:
    // Without a credential, the default one: the Kerberos ticket of the user.
    Handshake(std::string host, std::optional<Credential> credential);
    ~Handshake();
    // Takes the token of the server (base64, empty at the start) and gives the next one of the
    // client. Throws std::runtime_error.
    std::string step(const std::string &token);
    bool started() const;

private:
    struct State;
    std::unique_ptr<State> s_;
};

// The account of the Kerberos ticket of this desktop session. Throws when there is none.
std::string ticket_principal();

} // namespace sds
