// SPDX-License-Identifier: GPL-3.0-or-later
#include "gss.hpp"
#include "api.hpp"
#include <gssapi/gssapi.h>
#include <gssapi/gssapi_ext.h>

namespace sds {

static gss_OID_desc spnego = {6, const_cast<char *>("\x2b\x06\x01\x05\x05\x02")};

struct Handshake::State {
    std::string host;
    std::optional<Credential> credential;
    gss_cred_id_t cred = GSS_C_NO_CREDENTIAL;
    gss_ctx_id_t context = GSS_C_NO_CONTEXT;
    gss_name_t target = GSS_C_NO_NAME;
};

static void check(OM_uint32 major, OM_uint32 minor) {
    if (!GSS_ERROR(major)) return;
    std::string text;
    for (auto [code, type] : {std::pair{major, GSS_C_GSS_CODE}, std::pair{minor, GSS_C_MECH_CODE}}) {
        OM_uint32 more = 0, m;
        do {
            gss_buffer_desc b = GSS_C_EMPTY_BUFFER;
            if (code == 0 || gss_display_status(&m, code, type, GSS_C_NO_OID, &more, &b) != GSS_S_COMPLETE) break;
            if (b.length) text += (text.empty() ? "" : " - ") + std::string(static_cast<char *>(b.value), b.length);
            gss_release_buffer(&m, &b);
        } while (more);
    }
    throw std::runtime_error(text);
}

static gss_name_t import_name(const std::string &text, gss_OID type) {
    gss_buffer_desc b = {text.size(), const_cast<char *>(text.data())};
    gss_name_t name = GSS_C_NO_NAME;
    OM_uint32 minor, major = gss_import_name(&minor, &b, type, &name);
    check(major, minor);
    return name;
}

Handshake::Handshake(std::string host, std::optional<Credential> credential) : s_(new State) {
    s_->host = std::move(host);
    s_->credential = std::move(credential);
}

Handshake::~Handshake() {
    OM_uint32 minor;
    if (s_->context != GSS_C_NO_CONTEXT) gss_delete_sec_context(&minor, &s_->context, GSS_C_NO_BUFFER);
    if (s_->cred != GSS_C_NO_CREDENTIAL) gss_release_cred(&minor, &s_->cred);
    if (s_->target != GSS_C_NO_NAME) gss_release_name(&minor, &s_->target);
}

bool Handshake::started() const { return s_->context != GSS_C_NO_CONTEXT; }

std::string Handshake::step(const std::string &token) {
    OM_uint32 major, minor, m;
    if (s_->target == GSS_C_NO_NAME) {
        s_->target = import_name("HTTP@" + s_->host, GSS_C_NT_HOSTBASED_SERVICE);
        if (s_->credential) {
            // The realm of Kerberos has upper case letters; NTLM does not mind.
            std::string name = s_->credential->user;
            if (auto at = name.rfind('@'); at != std::string::npos)
                for (auto i = at; i < name.size(); i++) name[i] = g_ascii_toupper(name[i]);
            gss_name_t user = import_name(name, GSS_C_NT_USER_NAME);
            gss_buffer_desc password = {s_->credential->password.size(), s_->credential->password.data()};
            gss_OID_set_desc mechs = {1, &spnego};
            major = gss_acquire_cred_with_password(&minor, user, &password, GSS_C_INDEFINITE, &mechs, GSS_C_INITIATE, &s_->cred, nullptr, nullptr);
            gss_release_name(&m, &user);
            check(major, minor);
        }
    }
    // Without a credential of its own GSSAPI would take the ticket of the desktop, which can be of somebody else.
    if (s_->credential && s_->cred == GSS_C_NO_CREDENTIAL) throw std::runtime_error("No credential for " + s_->credential->user);
    gsize size = 0;
    guchar *raw = token.empty() ? nullptr : g_base64_decode(token.c_str(), &size);
    gss_buffer_desc in = {size, raw}, out = GSS_C_EMPTY_BUFFER;
    major = gss_init_sec_context(&minor, s_->cred, &s_->context, s_->target, &spnego, GSS_C_MUTUAL_FLAG, GSS_C_INDEFINITE,
                                 GSS_C_NO_CHANNEL_BINDINGS, raw ? &in : GSS_C_NO_BUFFER, nullptr, &out, nullptr, nullptr);
    g_free(raw);
    std::string answer;
    if (out.length) {
        char *b = g_base64_encode(static_cast<guchar *>(out.value), out.length);
        answer = b;
        g_free(b);
    }
    gss_release_buffer(&m, &out);
    check(major, minor);
    return answer;
}

std::string ticket_principal() {
    gss_name_t name = GSS_C_NO_NAME;
    gss_buffer_desc text = GSS_C_EMPTY_BUFFER;
    OM_uint32 minor, m, major = gss_inquire_cred(&minor, GSS_C_NO_CREDENTIAL, &name, nullptr, nullptr, nullptr);
    check(major, minor);
    major = gss_display_name(&minor, name, &text, nullptr);
    std::string r(static_cast<char *>(text.value), text.length);
    gss_release_buffer(&m, &text);
    gss_release_name(&m, &name);
    check(major, minor);
    return r;
}

} // namespace sds
