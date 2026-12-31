#!/usr/bin/env python3
"""Asks for NTLM inside SPNEGO in front of the mock server, as Windows does for "Negotiate" when there is no Kerberos.

  spnego_proxy.py --port N --upstream PORT

The accounts and the check of the password are those of ../../qt/tests/ntlm_proxy.py, which takes NTLM without SPNEGO.
"""
import pathlib, re

source = (pathlib.Path(__file__).resolve().parents[2] / "qt/tests/ntlm_proxy.py").read_text(encoding="utf-8")


def der(tag, *parts):
    data = b"".join(parts)
    size = len(data)
    head = bytes([size]) if size < 128 else bytes([0x81, size]) if size < 256 else bytes([0x82, size >> 8, size & 255])
    return bytes([tag]) + head + data


NTLM = bytes.fromhex("060a2b06010401823702020a")


def wrap(token):
    """NegTokenResp: accept-incomplete, NTLM, and its message."""
    return der(0xA1, der(0x30, der(0xA0, der(0x0A, b"\1")), der(0xA1, NTLM), der(0xA2, der(0x04, token))))


# The handler reads the NTLM message out of the wrapping, and wraps its challenge.
source = source.replace('message = base64.b64decode(token) if kind == "Negotiate" else b""', 'message = unwrap(base64.b64decode(token)) if kind == "Negotiate" else b""')
source = source.replace("base64.b64encode(answer)", "base64.b64encode(wrap(answer))")
# Windows gives the client the signing (0x10), sealing (0x20) and key exchange that it asked for; SPNEGO needs the first.
source = source.replace("0xA2898205)", "0xA2898205 | struct.unpack_from('<I', message, 12)[0] & 0x40000030)")
assert "unwrap(" in source and "wrap(answer)" in source and "0x40000030" in source


def unwrap(token):
    assert token[:1] in (b"\x60", b"\xa1"), "not SPNEGO"
    at = token.find(b"NTLMSSP\0")
    return token[at:] if at >= 0 else b""


exec(compile(source, "ntlm_proxy.py", "exec"), dict(globals(), __name__="__main__"))
