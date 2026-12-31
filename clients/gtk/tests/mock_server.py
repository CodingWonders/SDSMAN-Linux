#!/usr/bin/env python3
"""The mock server of the Motif client (../../motif/tests/mock_server.py), with what the tests of the GTK client need on top.

Takes the same options. Adds clients and a session to a transmission, disconnecting them, the web console setting, deleting
records by status, errors on demand, and catalogs of driver packs under /catalogs/ (see SDSMAN_CATALOGS).
"""
import pathlib

EXTRA = r'''
import hashlib, io, zipfile
settings["webConsoleEnabled"] = True
db["multicast"][0].update(connectedClients=2, startClientThreshold=5, activatedUtc=now(),
    session=dict(sessionId=77, blockSize=1408, fileLength=16_123_456_789, totalBlocks=11451319, sha256="ab" * 32, fallbackToUnicast=True, streams=[dict(index=0, address="239.0.0.1", port=64001, rateKBps=0), dict(index=1, address="239.0.0.2", port=64002, rateKBps=8000)]),
    clients=[dict(id=i, macAddress=f"00-15-5D-0C-0D-{i:02X}", ipAddress=f"192.168.0.{i}", computerName=f"CAST-{i}", percentComplete=i * 20, stream=0, joinedUtc=now()) for i in (1, 2)])
db["multicast"].append(dict(id=2, name="Broken", installImageId=2, imageName="Windows 11 Enterprise", type="ScheduledCast", state="Active", lastError="The network is not there.", startTimeUtc="2027-01-01T08:00:00Z", startClientThreshold=3, connectedClients=0, createdUtc=now(), clients=[]))


@route("DELETE", "multicast/{id}/clients/{client}")
def _(r, id, client):
    for c in find("multicast", "id", id)["clients"]:
        if str(c["id"]) == client: c.update(leftUtc=now(), disconnectReason="Disconnected by an administrator")
    changed("multicast")
@route("DELETE", "pending-devices")
def _(r):
    gone = [d for d in db["pending-devices"] if r.query.get("status", d["status"]) == d["status"]]
    for d in gone: db["pending-devices"].remove(d)
    changed("pendingDevices")
    return dict(deleted=len(gone))


def pack_zip():
    """A pack with a driver, and an empty file written as compressed data without data, which 7-Zip refuses."""
    data = io.BytesIO()
    with zipfile.ZipFile(data, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("Latitude/Win11/x64/network/nic/nic.inf", "[Version]\r\nClass=Net\r\nProvider=Contoso\r\n[Strings]\r\n")
        z.writestr("Latitude/Win11/x64/network/nic/nic.sys", b"\0" * 5000)
        info = zipfile.ZipInfo("Latitude/Win11/x64/network/nic/empty.txt")
        z.writestr(info, b"")
    raw = bytearray(data.getvalue())
    # Method 8 for the file without data, in both of its headers.
    name = b"Latitude/Win11/x64/network/nic/empty.txt"
    first, last = raw.find(name), raw.rfind(name)
    raw[first - 30 + 8:first - 30 + 10] = b"\x08\0"
    raw[last - 46 + 10:last - 46 + 12] = b"\x08\0"
    return bytes(raw)


PACK = pack_zip()
def zipped(files):  # 7-Zip goes by the content: a ZIP archive does for a .cab, an .exe and a .dtdrvpak
    data = io.BytesIO()
    with zipfile.ZipFile(data, "w", zipfile.ZIP_DEFLATED) as z:
        for n, t in files.items(): z.writestr(n, t)
    return data.getvalue()
def hp(host):
    good = hashlib.sha256(PACK).hexdigest()
    def pack(id, model, digest): return (
        f"<SoftPaq><Id>{id}</Id><Url>http://{host}/catalogs/hp.exe</Url><Size>{len(PACK)}</Size><SHA256>{digest}</SHA256></SoftPaq>",
        f"<ProductOSDriverPack><Architecture>64-bit</Architecture><SystemId>8a1b</SystemId><SystemName>{model}</SystemName><OSName>Windows 11 64-bit, 24H2</OSName><SoftPaqId>{id}</SoftPaqId></ProductOSDriverPack>")
    both = [pack("sp1", "HP EliteBook Mock", good), pack("sp2", "HP Tampered Mock", "0" * 64)]
    xml = "<NewDataSet><HPClientDriverPackCatalog><SoftPaqList>" + "".join(b[0] for b in both) + "</SoftPaqList><ProductOSDriverPackList>" + "".join(b[1] for b in both) + "</ProductOSDriverPackList></HPClientDriverPackCatalog></NewDataSet>"
    return zipped({"HPClientDriverPackCatalog.xml": xml})
INF = "[Version]\r\nClass=Net\r\nProvider=Contoso\r\n"
CREATED = zipped({"PAKDAT": "Driver Pack File", "DRIVERS/DRV_0000000001/nic.inf": INF, "DRIVERS/DRV_0000000002/audio.inf": INF, "DRV_METADATA.XML":
    "<pack><name>Office pack</name><drivers><driver ID='1'><mainFile>nic.inf</mainFile></driver><driver ID='2'><mainFile>audio.inf</mainFile></driver></drivers>"
    "<computers><computer><compinfo><manufacturer>Contoso</manufacturer><model>Desk 1</model></compinfo><drivers><driver>1</driver></drivers></computer></computers></pack>"})
def catalog(host):
    return f"""<?xml version="1.0" encoding="utf-8"?><ModelList><Model name="ThinkPad Mock"><Types><Type>21XX</Type></Types>
<SCCM os="win11" version="23H2" crc="{hashlib.sha256(PACK).hexdigest()}">http://{host}/catalogs/tp_mock.exe</SCCM></Model></ModelList>""".encode()


plain = Handler.handle_one
def handle_one(self):
    if self.path == "/catalogs/catalogv2.xml": return self.answer(200, catalog(self.headers["Host"]))
    if self.path == "/catalogs/tp_mock.exe": return self.answer(200, PACK)
    if self.path == "/catalogs/HPClientDriverPackCatalog.cab": return self.answer(200, hp(self.headers["Host"]))
    if self.path == "/catalogs/hp.exe": return self.answer(200, PACK)
    if self.path == "/catalogs/office.dtdrvpak": return self.answer(200, CREATED)
    if self.path == "/test/fail": state["fail"] = not state.get("fail"); return self.answer(204)
    if self.path == "/test/expire": sessions.clear(); return self.answer(204)
    if self.path == "/test/drop":
        state["gone"] = time.time() + 8
        changed("jobs")  # ends the requests that wait for changes
        return self.answer(204)
    if time.time() < state.get("gone", 0):
        self.close_connection = True  # without an answer, as when the server goes away
        return
    if state.get("fail") and self.path.startswith("/api/drivers"): raise Problem(500, "The database of the server is not available.")
    return plain(self)
Handler.handle_one = handle_one
'''

base = pathlib.Path(__file__).resolve().parents[2] / "motif/tests/mock_server.py"
head, tail = base.read_text(encoding="utf-8").split("\nparser = argparse", 1)
exec(compile(head + EXTRA + "\nparser = argparse" + tail, str(base), "exec"), {"__name__": "__main__", "__doc__": __doc__})
