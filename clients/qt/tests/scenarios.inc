// The scenarios of uitest.cpp.

const QStringList PageKeys{u"Overview"_s, u"Settings"_s, u"Jobs"_s, u"Multicast"_s, u"ImageGroups"_s, u"ImageGroup:Windows 11"_s, u"DriverPackages"_s, u"DriverGroups"_s,
                           u"DriverGroup:Latitude 7440"_s, u"Computers"_s, u"Pending"_s, u"ClientLogs"_s};

QString fileName(QString key)
{
    return key.remove(u':').remove(u' ');
}

Task<> start(QString account)
{
    co_await signIn(account, account);
    co_await until(inSession, u"the session"_s);
    co_await settle(1200);
}

Task<> readerScenario(MainWindow &)
{
    co_await shot(u"signin"_s);
    co_await signIn(u"admin"_s, u"wrong"_s);
    co_await until([] { return !message().isEmpty(); }, u"a message about the password"_s);
    co_await shot(u"wrong-password"_s);
    co_await signIn(u"nobody"_s, u"nobody"_s);
    co_await settle(800);
    expect(!message().isEmpty(), u"a message about the missing role"_s);
    co_await shot(u"no-role"_s);
    co_await start(u"reader"_s);
    for (const QString &key : PageKeys) {
        co_await go(key);
        co_await shot("reader-"_L1 + fileName(key));
        expect(message().isEmpty(), "no message on "_L1 + key + ": "_L1 + message());
        expect(!action(Loc("DriverGroupsPage")("btnDelete.Text")), "no delete action for a reader on "_L1 + key);
    }
}

/// Opens a dialog from a row of a page, takes pictures of it and closes it.
Task<> look(QString name, QString row, QString text, bool hasTabs)
{
    if (!row.isEmpty())
        co_await select(row);
    co_await act(text);
    if (!co_await until([] { return !inSession(); }, "dialog "_L1 + name, 5000))
        co_return;
    co_await settle(500);
    if (hasTabs)
        co_await tabs(name);
    else
        co_await shot(name);
    co_await close();
    co_await until(inSession, "the end of "_L1 + name, 5000);
}

/// Every page and most dialogs; in any language.
Task<> tourScenario(MainWindow &)
{
    co_await shot(u"signin"_s);
    co_await start(u"admin"_s);
    for (const QString &key : PageKeys) {
        co_await go(key);
        co_await shot(fileName(key));
        expect(message().isEmpty(), "no message on "_L1 + key + ": "_L1 + message());
        if (key == "Settings"_L1)
            co_await tabs(u"settings"_s);
    }
    const auto t = [](const char *section, const char *key) { return Localizer::text(QString::fromLatin1(section), QString::fromLatin1(key)); };
    co_await go(u"ImageGroups"_s);
    co_await look(u"new-image-group"_s, {}, t("ImageGroupsPage", "btnNewGroup.Text"), false);
    co_await look(u"edit-image-group"_s, u"Windows 11"_s, t("ImageGroupsPage", "btnEdit.Text"), false);
    co_await look(u"permissions"_s, u"Windows 11"_s, t("ImageGroupsPage", "btnPermissions.Text"), false);
    co_await look(u"delete-image-group"_s, u"Windows 11"_s, t("ImageGroupsPage", "btnDelete.Text"), false);
    co_await go(u"ImageGroup:Windows 11"_s);
    co_await look(u"image"_s, u"Windows 11 Pro"_s, t("ImagesPage", "btnDetails.Text"), true);
    co_await look(u"image-export"_s, u"Windows 11 Pro"_s, t("ImagesPage", "btnExport.Text"), false);
    co_await look(u"image-copy"_s, u"Windows 11 Pro"_s, t("ImagesPage", "btnCopy.Text"), false);
    co_await look(u"image-replace"_s, u"Windows 11 Pro"_s, t("ImagesPage", "btnReplace.Text"), false);
    co_await look(u"image-delete"_s, u"Windows 11 Pro"_s, t("ImagesPage", "btnDelete.Text"), false);
    co_await look(u"image-wizard"_s, {}, t("ImagesPage", "btnAddImages.Text"), false);
    co_await go(u"DriverPackages"_s);
    co_await look(u"driver"_s, u"Contoso Storage"_s, t("DriversPage", "btnDetails.Text"), true);
    co_await look(u"driver-to-group"_s, u"Contoso Storage"_s, t("DriversPage", "btnAddToGroup.Text"), false);
    co_await look(u"driver-delete"_s, u"Contoso Storage"_s, t("DriversPage", "btnDelete.Text"), false);
    co_await look(u"driver-wizard"_s, {}, t("DriversPage", "btnImport.Text"), false);
    co_await look(u"pack-wizard"_s, {}, t("DriversPage", "btnAddPack.Text"), false);
    co_await go(u"DriverGroups"_s);
    co_await look(u"new-driver-group"_s, {}, t("DriverGroupsPage", "btnNewGroup.Text"), false);
    co_await look(u"driver-group"_s, u"Latitude 7440"_s, t("DriverGroupsPage", "btnDetails.Text"), true);
    co_await look(u"driver-group-delete"_s, u"Latitude 7440"_s, t("DriverGroupsPage", "btnDelete.Text"), false);
    co_await go(u"Computers"_s);
    co_await look(u"computer"_s, u"PC-001"_s, t("ComputersPage", "btnDetails.Text"), true);
    co_await look(u"computer-delete"_s, u"PC-001"_s, t("ComputersPage", "btnDelete.Text"), false);
    co_await look(u"computer-wizard"_s, {}, t("ComputersPage", "btnAdd.Text"), false);
    co_await go(u"Pending"_s);
    co_await look(u"approve"_s, u"1"_s, t("PendingDevicesPage", "btnApprove.Text"), false);
    co_await look(u"reject"_s, u"1"_s, t("PendingDevicesPage", "btnReject.Text"), false);
    co_await go(u"Multicast"_s);
    co_await look(u"transmission"_s, {}, t("MulticastPage", "btnNew.Text"), false);
    co_await look(u"about"_s, {}, t("MainForm", "AboutToolStripMenuItem.Text"), false);
    co_await act(t("LinuxShell", "LockNow.Label"));
    co_await until([] { return !inSession(); }, u"the lock"_s);
    co_await shot(u"locked"_s);
}

/// Follows a wizard to its last page.
Task<> finishJobs(QString name)
{
    co_await until([] { return button(u"Close"_s) && allText().contains("Completing"_L1); }, "the end of "_L1 + name, 30000);
    co_await shot(name + "-done"_L1);
    co_await click(u"Close"_s);
    co_await until(inSession, "the end of "_L1 + name);
}

Task<> imagesScenario(MainWindow &)
{
    co_await start(u"admin"_s);
    co_await go(u"ImageGroups"_s);
    co_await act(u"New group"_s);
    type(u"Name"_s, u"Windows 11"_s);
    co_await click(u"Create"_s);
    co_await until([] { return message().contains("already exists"_L1); }, u"the error about the name"_s);
    co_await shot(u"duplicate"_s);
    type(u"Name"_s, u"Office"_s);
    type(u"Description"_s, u"New"_s);
    co_await click(u"Create"_s);
    co_await until(inSession, u"the end of the dialog"_s);
    co_await select(u"Office"_s);
    co_await act(u"Edit"_s);
    type(u"Name (renames the folder)"_s, u"Office 2"_s);
    co_await click(u"Save"_s);
    co_await until(inSession, u"the end of the dialog"_s);
    co_await select(u"Office 2"_s);
    co_await act(u"Permissions"_s);
    co_await click(u"Add"_s);
    co_await shot(u"permission-row"_s);
    co_await close();
    co_await until(inSession, u"the end of the dialog"_s);
    co_await go(u"ImageGroup:Office 2"_s);

    const QString wim = makeFile(u"install.wim"_s, QByteArray(3'000'000, 'w'));
    co_await act(u"Add images"_s);
    co_await click(u"Next"_s);
    type(u"Browse, or drop a file here"_s, wim);
    co_await shot(u"wizard-file"_s);
    co_await click(u"Next"_s);
    co_await until([] { return button(u"Select none"_s); }, u"the images of the file"_s);
    co_await shot(u"wizard-images"_s);
    co_await click(u"Next"_s);
    co_await shot(u"wizard-settings"_s);
    const auto *next = qobject_cast<QPushButton *>(button(u"Next"_s));
    expect(next && next->isDefault(), u"Next as the default button"_s);
    co_await click(u"Next"_s);
    co_await shot(u"wizard-review"_s);
    co_await click(u"Add"_s);
    co_await shot(u"wizard-job"_s);
    co_await finishJobs(u"image-wizard"_s);
    co_await until([] { return rows() == 3; }, u"three new images"_s);
    co_await shot(u"new-images"_s);

    co_await go(u"ImageGroup:Windows 11"_s);
    co_await select(u"Windows 11 Pro"_s);
    co_await act(u"Properties"_s);
    co_await settle(500);
    type(u"Description"_s, u"Changed"_s);
    co_await click(u"Apply"_s);
    co_await until([] { return button(u"Close"_s); }, u"Close after Apply"_s);
    co_await shot(u"applied"_s);
    visible<QTabWidget>().first()->setCurrentIndex(1);
    co_await click(u"Add..."_s);
    co_await shot(u"filter"_s);
    co_await close();
    co_await close();
    co_await until(inSession, u"the end of the dialog"_s);

    co_await select(u"Windows 11 Pro"_s);
    co_await act(u"Export"_s);
    co_await click(u"Export"_s);
    co_await settle(300);
    co_await shot(u"export-job"_s);
    co_await pickFile(output + "/exported.wim"_L1);
    co_await until([] { return QFile::exists(output + "/exported.wim"_L1); }, u"the exported file"_s);
    co_await until(inSession, u"the end of the export"_s);
    co_await shot(u"exported"_s);
    co_await select(u"Windows 11 Enterprise"_s);
    co_await act(u"Move"_s);
    co_await click(u"Move"_s);
    co_await until([] { return inSession() && rows() == 1; }, u"one image less"_s);
    co_await select(u"Windows 11 Pro"_s);
    co_await act(u"Disable"_s);
    co_await until([] { return action(u"Enable"_s); }, u"the disabled image"_s);
    co_await act(u"Delete"_s);
    co_await click(u"Yes"_s);
    co_await until([] { return rows() == 0; }, u"no image"_s);
    co_await shot(u"no-images"_s);

    co_await go(u"ImageGroups"_s);
    co_await select(u"Office 2"_s);
    co_await act(u"Delete"_s);
    co_await shot(u"delete-group"_s);
    co_await click(u"Delete"_s);
    co_await until([] { return !message().isEmpty(); }, u"the error about the images"_s);
    co_await shot(u"delete-group-refused"_s);
    co_await click(u"Also delete the 3 image(s) it contains"_s);
    co_await click(u"Delete"_s);
    co_await until([] { return inSession() && rows() == 3; }, u"the group gone"_s);
    co_await shot(u"groups-end"_s);
    co_await go(u"Jobs"_s);
    co_await shot(u"jobs"_s);
    table()->selectAll();
    co_await act(u"Properties"_s);
    co_await tabs(u"job"_s);
    co_await click(u"Next"_s);
    co_await shot(u"job-next"_s);
    co_await close();
}

/// A driver pack of two computers whose empty file is stored the way the old Driver Pack Creator did.
QString makePack()
{
    QProcess python;
    python.start(u"python3"_s, {u"-I"_s, u"-c"_s, QStringLiteral(R"(
import struct, sys, zlib
files = {"PAKDAT": b"Driver Pack File", "DRV_METADATA.XML": b"""<pack><name>Office pack</name><drivers><driver ID="1"><mainFile>net.inf</mainFile></driver><driver ID="2"><mainFile>audio.inf</mainFile></driver></drivers>
<computers><computer><compinfo><manufacturer>Dell Inc.</manufacturer><model>Latitude 7440</model></compinfo><drivers><driver>1</driver><driver>2</driver></drivers></computer>
<computer><compinfo><manufacturer>HP</manufacturer><model>EliteBook 840</model></compinfo><drivers><driver>1</driver></drivers></computer></computers></pack>""",
 "DRIVERS/DRV_0000000001/net.inf": b"[Version]", "DRIVERS/DRV_0000000001/empty.dat": None, "DRIVERS/DRV_0000000002/audio.inf": b"[Version]"}
out, central = b"", b""
for name, data in files.items():
    n, body, method = name.encode(), data or b"", 0 if data else 8
    fields = struct.pack("<HHHHHIIIHH", 20, 0, method, 0, 33, zlib.crc32(body), len(body), len(body), len(n), 0)
    central += b"PK\1\2" + struct.pack("<H", 20) + fields + struct.pack("<HHHII", 0, 0, 0, 0, len(out)) + n
    out += b"PK\3\4" + fields + n + body
open(sys.argv[1], "wb").write(out + central + struct.pack("<4sHHHHIIH", b"PK\5\6", 0, 0, len(files), len(files), len(central), len(out), 0))
)"), output + "/office.dtdrvpak"_L1});
    python.waitForFinished();
    expect(python.exitCode() == 0, QString::fromUtf8(python.readAllStandardError()));
    return output + "/office.dtdrvpak"_L1;
}

Task<> driversScenario(MainWindow &)
{
    co_await start(u"admin"_s);
    co_await go(u"DriverPackages"_s);
    co_await act(u"Add drivers"_s);
    type(u"Browse, or drop a file here"_s, makeFile(u"nic.zip"_s, "PK"));
    co_await click(u"Next"_s);
    co_await until([] { return button(u"Do not add the drivers to a group now"_s); }, u"the groups"_s);
    co_await shot(u"driver-groups"_s);
    co_await click(u"Next"_s);
    co_await until([] { return !message().isEmpty(); }, u"the question for a group"_s);
    if (auto *way = visible<QRadioButton>().value(1))
        way->setChecked(true);
    type(u"Name"_s, u"Fresh"_s);
    co_await click(u"Next"_s);
    co_await shot(u"driver-settings"_s);
    co_await click(u"Next"_s);
    co_await shot(u"driver-review"_s);
    co_await click(u"Add"_s);
    co_await finishJobs(u"driver-wizard"_s);
    co_await until([] { return rows() == 5; }, u"one more driver"_s);

    co_await act(u"Add driver pack"_s);
    type(u"Browse, or drop a file here"_s, output + "/nothing.dtdrvpak"_L1);
    co_await click(u"Next"_s);
    co_await until([] { return message().contains("does not exist"_L1); }, u"the error about the file"_s);
    type(u"Browse, or drop a file here"_s, makePack());
    co_await click(u"Next"_s);
    co_await until([] { return allText().contains("Office pack"_L1); }, u"the computers of the pack"_s);
    co_await shot(u"pack-computers"_s);
    co_await click(u"Next"_s);
    co_await shot(u"pack-review"_s);
    co_await click(u"Back"_s);
    co_await click(u"Next"_s);
    co_await click(u"Add"_s);
    co_await shot(u"pack-sending"_s);
    co_await finishJobs(u"pack"_s);
    co_await go(u"DriverGroups"_s);
    co_await until([] { return rows() == 5; }, u"two groups of the pack"_s);
    co_await shot(u"groups"_s);

    // One driver of the pack is for both computers, so deleting one group with its packages takes it from the other.
    co_await select(u"Dell Latitude 7440"_s);
    co_await act(u"Delete"_s);
    if (auto *with = visible<QCheckBox>().value(0))
        with->setChecked(true);
    co_await shot(u"delete-with-packages"_s);
    expect(allText().contains("HP EliteBook 840"_L1), u"the other group in the warning"_s);
    co_await click(u"Delete"_s);
    co_await until([] { return inSession() && rows() == 4; }, u"one group less"_s);
    co_await go(u"DriverPackages"_s);
    co_await until([] { return rows() == 5; }, u"the packages of the group gone"_s);
    co_await go(u"DriverGroups"_s);
    co_await select(u"Fresh"_s);
    co_await act(u"Delete"_s);
    co_await click(u"Delete"_s);
    co_await until([] { return inSession() && rows() == 3; }, u"another group less"_s);
    co_await go(u"DriverPackages"_s);
    co_await until([] { return rows() == 5; }, u"its packages still there"_s);

    co_await select(u"Contoso Audio"_s);
    co_await act(u"Add to group"_s);
    co_await click(u"Add"_s);
    co_await until(inSession, u"the end of the dialog"_s);
    co_await select(u"Contoso Audio"_s);
    co_await act(u"Disable"_s);
    co_await until([] { return action(u"Enable"_s); }, u"the disabled driver"_s);
    co_await shot(u"driver-end"_s);
    co_await go(u"DriverGroup:Latitude 7440"_s);
    co_await select(u"Contoso Storage"_s);
    co_await act(u"Remove from group"_s);
    co_await settle(500);
    co_await shot(u"removed"_s);
    if (!inSession())
        co_await click(u"Yes"_s);
    co_await act(u"Add packages"_s);
    co_await shot(u"add-packages"_s);
    co_await close();
    co_await until(inSession, u"the end of the dialog"_s);
    // The page of a group that somebody else deletes.
    co_await go(u"DriverGroups"_s);
    co_await act(u"New group"_s);
    type(u"Name"_s, u"Everything"_s);
    co_await click(u"Save"_s);
    co_await until([] { return message().contains("already exists"_L1); }, u"the error about the name"_s);
    co_await close();
}

Task<> clientsScenario(MainWindow &window)
{
    co_await start(u"admin"_s);
    co_await go(u"Computers"_s);
    co_await act(u"Add computer"_s);
    type(u"Name"_s, u"new-pc"_s);
    type(u"MAC address"_s, u"zz"_s);
    co_await click(u"Next"_s);
    co_await until([] { return !message().isEmpty(); }, u"the error about the address"_s);
    co_await shot(u"bad-mac"_s);
    type(u"MAC address"_s, u"00:15:5D:01:02:01"_s);
    co_await click(u"Next"_s);
    co_await until([] { return message().contains("PC-001"_L1); }, u"the error about the other computer"_s);
    type(u"MAC address"_s, u"00:15:5D:01:02:FF"_s);
    co_await click(u"Next"_s);
    co_await settle(400);
    co_await shot(u"domain"_s);
    co_await click(u"Next"_s);
    co_await settle(400);
    if (auto *group = qobject_cast<QComboBox *>(input(u"Only show images of this group"_s))) {
        group->setCurrentIndex(1);
        Q_EMIT group->activated(1);
    }
    co_await shot(u"boot"_s);
    co_await click(u"Next"_s);
    co_await click(u"Next"_s);
    co_await shot(u"computer-review"_s);
    co_await click(u"Add"_s);
    co_await until([] { return allText().contains("NEW-PC"_L1, Qt::CaseInsensitive) && button(u"Finish"_s); }, u"the new computer"_s);
    co_await shot(u"computer-done"_s);
    co_await click(u"Finish"_s);
    co_await until([] { return inSession() && rows() == 41; }, u"one more computer"_s);
    type(u"Name or MAC"_s, u"new-pc"_s);
    co_await click(u"Search"_s);
    co_await until([] { return rows() == 1; }, u"the search"_s);
    co_await select(u"new-pc"_s);
    co_await act(u"Unattend"_s);
    co_await settle(300);
    co_await shot(u"unattend"_s);
    co_await close();
    co_await until(inSession, u"the end of the dialog"_s);
    co_await select(u"new-pc"_s);
    co_await act(u"Delete"_s);
    co_await click(u"Delete"_s);
    co_await until([] { return inSession() && rows() == 0; }, u"the computer gone"_s);

    co_await go(u"Pending"_s);
    co_await select(u"1"_s);
    co_await act(u"Approve"_s);
    type(u"Computer name"_s, u"OFFICE-1"_s);
    co_await click(u"Approve"_s);
    co_await until([] { return inSession() && rows() == 2; }, u"one device less"_s);
    co_await select(u"2"_s);
    co_await act(u"Reject"_s);
    co_await click(u"Reject"_s);
    co_await until([] { return inSession() && rows() == 1; }, u"another device less"_s);
    co_await shot(u"pending"_s);
    co_await act(u"Approve all"_s);
    co_await shot(u"approve-all"_s);
    co_await click(u"Approve"_s);
    co_await until([] { return inSession() && rows() == 0; }, u"no device"_s);

    co_await go(u"Multicast"_s);
    co_await act(u"New transmission"_s);
    if (auto *kind = qobject_cast<QComboBox *>(input(u"Start"_s))) {
        kind->setCurrentIndex(1);
        Q_EMIT kind->activated(1);
    }
    type(u"Name"_s, u"Morning"_s);
    co_await shot(u"scheduled"_s);
    co_await click(u"Create"_s);
    co_await until([] { return inSession() && rows() == 2; }, u"the transmission"_s);
    co_await select(u"Morning"_s);
    co_await act(u"Start"_s);
    co_await settle(600);
    co_await shot(u"started"_s);
    co_await act(u"Delete"_s);
    co_await click(u"Yes"_s);
    co_await until([] { return inSession() && rows() == 1; }, u"the transmission gone"_s);

    // Settings that are not saved.
    co_await go(u"Settings"_s);
    type(u"Pending message"_s, u"Changed"_s);
    co_await go(u"Jobs"_s);
    co_await shot(u"unsaved"_s);
    co_await click(u"Cancel"_s);
    expect(input(u"Pending message"_s), u"still the settings"_s);
    QMetaObject::invokeMethod(&window, &QWidget::close, Qt::QueuedConnection);
    co_await settle();
    co_await click(u"Cancel"_s);
    expect(inSession(), u"the window still open"_s);
    type(u"Pending poll interval (s)"_s, u"abc"_s);
    co_await go(u"Jobs"_s);
    co_await click(u"Save settings"_s);
    co_await settle(500);
    co_await shot(u"bad-number"_s);
    expect(!message().isEmpty() && input(u"Pending message"_s), u"an error about the number"_s);
    type(u"Pending poll interval (s)"_s, u"12"_s);
    co_await go(u"Jobs"_s);
    co_await click(u"Save settings"_s);
    co_await until([] { return action(u"Update automatically"_s); }, u"the jobs"_s);
    co_await go(u"Settings"_s);
    const auto *text = qobject_cast<QLineEdit *>(input(u"Pending message"_s));
    expect(text && text->text() == "Changed"_L1, u"the saved text"_s);
    type(u"Pending message"_s, u"Lost"_s);
    co_await go(u"Jobs"_s);
    co_await click(u"Discard changes"_s);
    co_await until([] { return action(u"Update automatically"_s); }, u"the jobs"_s);

    // Another language and other colors while signed in.
    co_await act(u"Deutsch"_s);
    co_await settle(600);
    co_await shot(u"german"_s);
    co_await act(u"Dunkel"_s);
    co_await settle(1500);
    expect(Theme::isDark(), u"dark colors"_s);
    co_await shot(u"dark"_s);
    co_await go(u"Overview"_s);
    co_await shot(u"dark-overview"_s);
    co_await act(u"English"_s);
    co_await settle(600);

    // Lock.
    co_await act(u"Lock"_s);
    co_await until([] { return button(u"Unlock"_s); }, u"the lock"_s);
    expect(!window.isVisible(), u"the window hidden"_s);
    type(u"Password"_s, u"wrong"_s);
    co_await click(u"Unlock"_s);
    co_await until([] { return !message().isEmpty(); }, u"the error about the password"_s);
    co_await shot(u"lock-wrong"_s);
    type(u"Password"_s, u"admin"_s);
    co_await click(u"Unlock"_s);
    co_await until(inSession, u"the session"_s);
    co_await go(u"Computers"_s);
    co_await shot(u"unlocked"_s);
    co_await act(u"Sign out"_s);
    co_await until([] { return button(u"Sign in"_s); }, u"the sign-in dialog"_s);
    co_await start(u"reader"_s);
    co_await shot(u"again"_s);
}

Task<> migrationScenario(MainWindow &)
{
    co_await start(u"admin"_s);
    co_await act(u"Migrate data from WDS server..."_s);
    co_await settle(500);
    co_await shot(u"wds-welcome"_s);
    co_await click(u"Next"_s);
    co_await until([] { return allText().contains("Clear what"_L1); }, u"the inventory"_s);
    co_await shot(u"wds-inventory"_s);
    co_await click(u"Next"_s);
    if (auto *stop = visible<QCheckBox>().value(0))
        stop->setChecked(true);
    co_await shot(u"wds-options"_s);
    co_await click(u"Next"_s);
    co_await shot(u"wds-confirm"_s);
    co_await click(u"Migrate"_s);
    co_await settle(1500);
    co_await shot(u"wds-running"_s);
    co_await finishJobs(u"wds"_s);
    co_await settle(3000); // the tree follows
    co_await go(u"ImageGroup:Legacy"_s);
    co_await shot(u"wds-images"_s);
}

/// SERVER uses a certificate of its own.
Task<> httpsScenario(MainWindow &)
{
    static constexpr Loc loc("MainForm");
    co_await until([] { return button(u"Sign in"_s); }, u"the sign-in dialog"_s);
    for (const bool trusts : {false, true}) {
        co_await signIn(u"admin"_s, u"admin"_s);
        co_await until([] { return qobject_cast<QMessageBox *>(top()); }, u"the question about the certificate"_s);
        const auto *box = qobject_cast<QMessageBox *>(top());
        expect(box && bare(box->defaultButton()->text()) == "Cancel"_L1, u"Cancel as the default"_s);
        co_await shot(u"certificate"_s);
        co_await click(trusts ? u"Trust and connect"_s : u"Cancel"_s);
        if (!trusts) {
            co_await until([] { return message().contains("not trusted"_L1); }, u"the message about the certificate"_s);
            co_await shot(u"not-trusted"_s);
        }
    }
    co_await until(inSession, u"the session"_s);
    co_await settle(500);
    co_await act(u"Sign out"_s);
    co_await start(u"admin"_s); // without a question this time
    co_await shot(u"trusted"_s);
}

/// SERVER is ntlm_proxy.py.
Task<> accountScenario(MainWindow &)
{
    static constexpr Loc loc("MainForm");
    co_await until([] { return button(u"Sign in"_s); }, u"the sign-in dialog"_s);
    const auto tryAccount = [](QString user, QString password) -> Task<> {
        button(loc("rbOtherUserSignIn.Text"))->click();
        type(loc("Label3.Text"), server);
        type(loc("lblUserName.Text"), user);
        type(loc("lblPassword.Text"), password);
        co_await click(loc("btnSignIn.Text"));
    };
    button(loc("rbWindowsSignIn.Text"))->click();
    type(loc("Label3.Text"), server);
    co_await click(loc("btnSignIn.Text"));
    co_await until([] { return !message().isEmpty(); }, u"the message about the ticket"_s);
    co_await shot(u"no-ticket"_s);
    co_await tryAccount(u"SDS\\admin"_s, u"wrong"_s);
    co_await until([] { return message().contains("this account"_L1); }, u"the message about the account"_s);
    co_await shot(u"account-refused"_s);
    co_await tryAccount(u"SDS\\admin"_s, u"admin"_s);
    co_await until(inSession, u"the session"_s);
    for (const QString &key : PageKeys)
        co_await go(key);
    expect(message().isEmpty(), message());
    co_await shot(u"account"_s);
    co_await act(u"Lock"_s);
    co_await until([] { return button(u"Unlock"_s); }, u"the lock"_s);
    type(u"Password"_s, u"wrong"_s);
    co_await click(u"Unlock"_s);
    co_await until([] { return !message().isEmpty(); }, u"the error about the password"_s);
    type(u"Password"_s, u"admin"_s);
    co_await click(u"Unlock"_s);
    co_await until(inSession, u"the session"_s);
}

/// SERVER is a port where nothing listens yet: this one starts and stops the mock server itself.
Task<> lostScenario(MainWindow &)
{
    const QString port = server.section(u':', -1);
    const auto run = [port](QProcess &mock) { mock.start(u"python3"_s, {qEnvironmentVariable("MOCK_SERVER"), u"--port"_s, port}); };
    QProcess first;
    run(first);
    co_await settle(1000);
    co_await start(u"admin"_s);
    co_await go(u"Computers"_s);
    // Somebody else changes something.
    const auto other = [port](QString code) {
        QProcess::startDetached(u"python3"_s, {u"-I"_s, u"-c"_s, u"import http.client,json\nc=http.client.HTTPConnection('127.0.0.1',%1)\nc.request('POST','/api/auth/login',json.dumps(dict(userName='admin',password='admin')),{'Content-Type':'application/json'})\nr=c.getresponse();r.read();h={'Cookie':r.getheader('Set-Cookie').split(';')[0],'X-SDS-Request':'1','Content-Type':'application/json'}\n%2"_s.arg(port, code)});
    };
    other(u"c.request('DELETE','/api/computers/1',headers=h)\nc.getresponse()"_s);
    co_await until([] { return rows() == 39; }, u"the change of another client"_s, 8000);
    co_await go(u"DriverGroup:Everything"_s);
    other(u"c.request('DELETE','/api/driver-groups/Everything',headers=h)\nc.getresponse()"_s);
    co_await until([] { return action(u"Show packages"_s); }, u"the page of all groups"_s, 8000);
    co_await go(u"Computers"_s);
    first.kill();
    first.waitForFinished();
    co_await until([] { return button(u"Try now"_s); }, u"the message about the connection"_s, 20000);
    co_await shot(u"lost"_s);
    QProcess second;
    run(second);
    co_await settle(1500);
    co_await click(u"Try now"_s);
    // The new server does not know the session.
    co_await until([] { return button(u"Sign in again"_s); }, u"the end of the session"_s, 20000);
    co_await shot(u"ended"_s);
    co_await click(u"Sign in again"_s);
    co_await until([] { return button(u"Sign in"_s); }, u"the sign-in dialog"_s);
    second.kill();
    second.waitForFinished();
    co_await signIn(u"admin"_s, u"admin"_s);
    co_await until([] { return !message().isEmpty(); }, u"the error about the server"_s, 20000);
    co_await shot(u"no-server"_s);
}

/// Saves a password in the keyring. Only for a D-Bus session and a keyring of the test.
Task<> walletScenario(MainWindow &)
{
    static constexpr Loc loc("MainForm");
    const auto remember = [] { return qobject_cast<QCheckBox *>(button(loc("cbRememberWithHello.Text"))); };
    co_await until([] { return button(u"Sign in"_s); }, u"the sign-in dialog"_s);
    button(loc("rbPasswordSignIn.Text"))->click();
    expect(remember() && remember()->isEnabled(), u"a keyring"_s);
    if (!remember())
        co_return;
    remember()->setChecked(true);
    co_await signIn(u"admin"_s, u"admin"_s);
    co_await until(inSession, u"the session"_s);
    co_await settle(1500);
    co_await act(u"Sign out"_s);
    co_await until([] { return button(u"Sign in"_s); }, u"the sign-in dialog"_s);
    co_await settle(500);
    co_await shot(u"saved"_s);
    co_await click(u"Sign in"_s); // no password typed
    co_await until(inSession, u"the session with the saved password"_s);
    co_await act(u"Sign out"_s);
    co_await until([] { return button(u"Sign in"_s); }, u"the sign-in dialog"_s);
    co_await settle(500);
    remember()->setChecked(false);
    co_await settle(1000);
    co_await click(u"Sign in"_s);
    co_await settle(1000);
    expect(!inSession(), u"no session without the forgotten password"_s);
    co_await shot(u"forgotten"_s);
}

/// The colors change under open dialogs.
Task<> colorsScenario(MainWindow &)
{
    const auto readable = [](const QString &where) {
        const QList<QLabel *> labels = visible<QLabel>();
        for (const QLabel *label : labels) {
            const QColor text = label->palette().color(QPalette::WindowText);
            const QColor back = label->palette().color(QPalette::Window);
            expect(label->text().isEmpty() || std::abs(text.lightness() - back.lightness()) > 50, where + ": readable "_L1 + label->text().left(40));
        }
    };
    co_await until([] { return button(u"Sign in"_s); }, u"the sign-in dialog"_s);
    co_await click(u"Sign in"_s); // with an error on it
    for (const QString &mode : {u"Dark"_s, u"Light"_s, u"Dark"_s}) {
        Theme::applyColorMode(mode);
        co_await settle(500);
        expect(Theme::isDark() == (mode == "Dark"_L1), mode);
        readable("sign-in "_L1 + mode);
        const QColor bar = top()->findChild<MessageBar *>()->grab().toImage().pixelColor(4, 12);
        expect((bar.lightness() < 128) == Theme::isDark(), "the message in "_L1 + mode);
        co_await shot("signin-"_L1 + mode);
    }
    co_await start(u"admin"_s);
    co_await go(u"ImageGroups"_s);
    co_await go(u"ImageGroup:Windows 11"_s);
    co_await select(u"Windows 11 Pro"_s);
    co_await act(u"Properties"_s);
    co_await settle(500);
    for (const QString &mode : {u"Light"_s, u"Dark"_s}) {
        Theme::applyColorMode(mode);
        co_await settle(500);
        readable("properties "_L1 + mode);
        co_await shot("properties-"_L1 + mode);
    }
    co_await close();
    co_await until(inSession, u"the end of the dialog"_s);
    co_await settle(1500);
    readable(u"page"_s);
    co_await shot(u"page"_s);
    co_await act(u"Add images"_s);
    readable(u"wizard"_s);
    co_await shot(u"wizard"_s);
}

/// Takes more than a minute. The preferences say to lock after one minute.
Task<> idleScenario(MainWindow &window)
{
    co_await start(u"admin"_s);
    co_await go(u"ImageGroups"_s);
    co_await act(u"New group"_s);
    co_await settle(65000);
    expect(!button(u"Unlock"_s), u"no lock over an open dialog"_s);
    co_await close();
    QElapsedTimer time;
    time.start();
    co_await until([] { return button(u"Unlock"_s); }, u"the lock"_s, 75000);
    expect(time.elapsed() > 50000 && !window.isVisible(), u"the lock after a minute"_s);
    co_await shot(u"idle-lock"_s);
}

/// SERVER is a real one, over HTTPS. Signs in once, with a name that no account has.
Task<> strangerScenario(MainWindow &)
{
    const auto attempt = [] { return signIn(u"sdsman-qt-test-no-such-user"_s, u"not-a-password"_s); };
    co_await attempt();
    if (!co_await until([] { return qobject_cast<QMessageBox *>(top()); }, u"the question about the certificate"_s))
        co_return;
    const auto *box = qobject_cast<QMessageBox *>(top());
    expect(bare(box->defaultButton()->text()) == "Cancel"_L1, u"Cancel as the default"_s);
    printf("%s\n", qUtf8Printable(box->text()));
    co_await shot(u"certificate"_s);
    co_await click(u"Cancel"_s); // nothing was sent yet
    co_await until([] { return message().contains("not trusted"_L1); }, u"the message about the certificate"_s);
    co_await shot(u"not-trusted"_s);
    co_await attempt();
    if (!co_await until([] { return qobject_cast<QMessageBox *>(top()); }, u"the question about the certificate again"_s))
        co_return;
    co_await click(u"Trust and connect"_s);
    co_await until([] { return qobject_cast<SignInDialog *>(top()) && !message().isEmpty(); }, u"the refusal"_s, 30000);
    printf("%s\n", qUtf8Printable(message()));
    expect(!inSession(), u"no session"_s);
    co_await shot(u"refused"_s);
}

/// Creates, changes and deletes one group of the test on the page of groups. Touches nothing else.
Task<> ownGroup(QString page, QString create, QString edit, QString renamed)
{
    static const QString Name = u"SDSMAN-Qt-test"_s;
    const auto find = [](const QString &name) {
        for (int row = 0; row < rows(); ++row) {
            if (table()->model()->index(row, 0).data().toString() == name)
                return row;
        }
        return -1;
    };
    const auto isChosen = [](const QString &name) { return table() && table()->selectedItems().size() == 1 && str(table()->selectedItem(), "name") == name; };
    co_await go(page);
    co_await settle(1500);
    if (!action(u"New group"_s))
        co_return; // a reader
    if (find(Name) >= 0 || find(renamed) >= 0) {
        report(page + ": a group of the test is there already, so nothing was done"_L1);
        co_return;
    }
    co_await act(u"New group"_s);
    type(u"Name"_s, Name);
    type(u"Description"_s, u"Made by a test, can be deleted"_s);
    co_await click(create);
    if (!co_await until([find] { return inSession() && find(Name) >= 0; }, page + ": the new group"_L1, 30000))
        co_return;
    co_await shot(fileName(page) + "-created"_L1);
    co_await select(Name);
    if (!isChosen(Name))
        co_return;
    co_await act(edit);
    co_await settle(800);
    if (renamed != Name)
        type(u"Name (renames the folder)"_s, renamed);
    type(u"Description"_s, u"Changed by a test, can be deleted"_s);
    co_await shot(fileName(page) + "-edit"_L1);
    co_await click(button(u"Save"_s) ? u"Save"_s : u"OK"_s);
    co_await until([find, renamed] { return inSession() && find(renamed) >= 0; }, page + ": the changed group"_L1, 30000);
    co_await settle(500);
    co_await shot(fileName(page) + "-changed"_L1);
    co_await select(renamed);
    if (!isChosen(renamed)) {
        report(page + ": the group of the test was left there"_L1);
        co_return;
    }
    co_await act(u"Delete"_s);
    if (!co_await until([] { return !inSession(); }, u"the question"_s) || !allText().contains(renamed)) {
        report(page + ": the group of the test was left there"_L1);
        co_return;
    }
    co_await shot(fileName(page) + "-delete"_L1);
    co_await click(u"Delete"_s);
    co_await until([find, renamed] { return inSession() && find(renamed) < 0; }, page + ": the group gone"_L1, 30000);
    co_await shot(fileName(page) + "-end"_L1);
}

/// SERVER may be a real one. The user signs in; then this looks at everything and only changes what it made itself.
Task<> signedInScenario(MainWindow &)
{
    if (server.startsWith("127.0.0.1:"_L1))
        co_await signIn(u"admin"_s, u"admin"_s); // the stand-in server
    if (!co_await until(inSession, u"somebody to sign in"_s, 1200000))
        co_return;
    co_await settle(3000);
    QStringList keys{u"Overview"_s, u"Settings"_s, u"Jobs"_s, u"Multicast"_s, u"ImageGroups"_s, u"DriverPackages"_s, u"DriverGroups"_s, u"Computers"_s, u"Pending"_s, u"ClientLogs"_s};
    for (const QString &prefix : {u"ImageGroup:"_s, u"DriverGroup:"_s}) {
        const QStringList known = visible<NavigationTree>().isEmpty() ? QStringList() : [&prefix] {
            QStringList found;
            for (QTreeWidgetItemIterator it(visible<NavigationTree>().first()); *it; ++it) {
                if (const QString key = (*it)->data(0, Qt::UserRole).toString(); key.startsWith(prefix))
                    found << key;
            }
            return found;
        }();
        keys << known.mid(0, 1);
    }
    for (int i = 0; i < keys.size(); ++i) {
        const QString key = keys.at(i);
        co_await go(key);
        co_await settle(2500);
        checkFit(key);
        co_await shot(QString::number(i) + u'-' + key.section(u':', 0, 0) + (key.contains(u':') ? u"-one"_s : QString()));
        expect(message().isEmpty(), key.section(u':', 0, 0) + ": "_L1 + message());
        printf("%s: %d rows\n", qUtf8Printable(key.section(u':', 0, 0)), rows());
        // The properties of the first row are only looked at.
        if (key == "Overview"_L1 || key == "Settings"_L1 || rows() < 1 || !action(u"Properties"_s))
            continue;
        table()->selectionModel()->select(table()->model()->index(0, 0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        co_await settle(200);
        if (!action(u"Properties"_s)->isEnabled())
            continue;
        co_await act(u"Properties"_s);
        if (!co_await until([] { return !inSession(); }, u"the properties"_s))
            continue;
        co_await settle(1500);
        expect(message().isEmpty(), "properties: "_L1 + message());
        co_await tabs(key.section(u':', 0, 0) + "-properties"_L1);
        co_await close();
        co_await until(inSession, u"the end of the dialog"_s);
    }
    co_await ownGroup(u"ImageGroups"_s, u"Create"_s, u"Edit"_s, u"SDSMAN-Qt-test 2"_s);
    co_await ownGroup(u"DriverGroups"_s, u"Save"_s, u"Properties"_s, u"SDSMAN-Qt-test"_s);
    co_await act(u"Sign out"_s);
    co_await until([] { return qobject_cast<SignInDialog *>(top()); }, u"the sign-in dialog"_s);
}

const QHash<QString, std::function<Task<>(MainWindow &)>> &scenarios()
{
    static const QHash<QString, std::function<Task<>(MainWindow &)>> all{
        {u"reader"_s, readerScenario}, {u"tour"_s, tourScenario}, {u"images"_s, imagesScenario}, {u"drivers"_s, driversScenario}, {u"clients"_s, clientsScenario},
        {u"migration"_s, migrationScenario}, {u"https"_s, httpsScenario}, {u"account"_s, accountScenario}, {u"lost"_s, lostScenario}, {u"idle"_s, idleScenario}, {u"wallet"_s, walletScenario}, {u"colors"_s, colorsScenario}, {u"stranger"_s, strangerScenario}, {u"signedin"_s, signedInScenario},
    };
    return all;
}
