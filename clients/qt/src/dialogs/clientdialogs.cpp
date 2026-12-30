#include "common.h"

#include <QCheckBox>
#include <QClipboard>
#include <QGuiApplication>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QScopedValueRollback>
#include <QTabWidget>
#include <QTimer>

using namespace Qt::StringLiterals;

namespace
{
QStringList names(const JsonList &items)
{
    QStringList result;
    for (const Json &item : items)
        result << str(item, "name");
    return result;
}

class DeleteComputersDialog : public BatchDialog
{
    static constexpr Loc loc{"ComputerDeleteDialog"};

public:
    DeleteComputersDialog(Api &api, const JsonList &computers, QWidget *parent)
        : BatchDialog(computers.size() == 1 ? loc.f("Delete.Label", str(computers.first(), "name")) : loc.f("DeleteComputers.Label", int(computers.size())), computers, parent)
        , m_api(api)
    {
        const bool one = computers.size() == 1;
        QVBoxLayout *texts = addWarning(one ? loc.f("Delete.Label", str(computers.first(), "name")) + "?\n\n"_L1 + loc("lblLead.Text") : loc.f("DeletingTheseComputersRemovesTheir.Message", names(computers).join(", "_L1)));
        m_directory = new QCheckBox(loc(one ? "chkDeleteFromDirectory.Text" : "AlsoDeleteActiveDirectoryObjects.Message"));
        texts->addWidget(m_directory);
        texts->addStretch(1);
        setDeleteButton(loc("btnOk.Text"));
    }

protected:
    Task<> submit() override
    {
        const QString query = Api::query({{"deleteFromDirectory", m_directory->isChecked() ? u"true"_s : QString()}});
        const auto work = [this, query](Json computer) -> Task<> { co_await m_api.remove("api/computers/"_L1 + str(computer, "id") + query); };
        co_await runAll(work, [](const Json &c) { return str(c, "name") + ": "_L1; });
    }

private:
    Api &m_api;
    QCheckBox *m_directory;
};

class ComputerProperties : public PropertiesDialog
{
    static constexpr Loc loc{"ComputerPropertiesDialog"};

public:
    ComputerProperties(Api &api, const Json &computer, bool canEdit, bool unattend, QWidget *parent)
        : PropertiesDialog({}, canEdit, parent)
        , m_api(api)
    {
        Choices architectures;
        for (const QString &architecture : Values::Architectures)
            architectures.append({architecture, architecture});

        QVBoxLayout *general = addTab(loc("tpGeneral.Text"));
        m_name = new FieldsForm({Field::text("name", Loc("ComputersPage")("colName.HeaderText"))});
        addHeader(general, u"computer"_s, m_name);
        m_general = new FieldsForm({
            Field::text("macAddress", caption(loc("lblMacCaption.Text")), {}, u"00-11-22-33-44-55"_s),
            Field::text("smbiosGuid", caption(loc("lblGuidCaption.Text"))),
            Field::choice("architecture", caption(loc("lblArchitectureCaption.Text")), architectures, {}, loc("Any.Label")),
            Field::text("description", caption(loc("lblDescriptionCaption.Text"))),
        });
        general->addWidget(m_general);
        m_state = new FieldsForm({
            Field::info("origin", caption(loc("lblOriginCaption.Text")), {}),
            Field::info("lastSeen", caption(loc("lblLastSeenCaption.Text")), {}),
            Field::info("created", caption(loc("lblCreatedCaption.Text")), {}),
            Field::info("modified", caption(loc("lblModifiedCaption.Text")), {}),
        });
        general->addWidget(m_state);
        general->addStretch(1);

        QVBoxLayout *boot = addTab(loc("tpBoot.Text"));
        boot->addWidget(makeLabel(loc("lblBootIntro.Text")));
        m_boot = new FieldsForm({
            Field::text("referralServer", caption(loc("lblReferralCaption.Text"))),
            Field::text("bootProgram", caption(loc("lblBootProgramCaption.Text"))),
            Field::text("bootImagePath", caption(loc("lblBootImageCaption.Text"))),
            Field::text("imageGroup", caption(loc("lblImageGroupCaption.Text"))),
            Field::choice("installImageId", caption(loc("lblInstallImageCaption.Text")), {}),
        });
        boot->addWidget(m_boot);
        boot->addStretch(1);

        QVBoxLayout *answers = addTab(loc("tpUnattend.Text"));
        answers->addWidget(makeLabel(loc("lblUnattendIntro.Text")));
        m_unattend = new UnattendOption(loc, loc("SelectClientUnattendFile.Label"), canEdit, [this](const QString &text) {
            if (text.isEmpty())
                messages()->clear();
            else
                messages()->showMessage(text, MessageBar::Error);
        });
        answers->addWidget(m_unattend);
        answers->addStretch(1);
        acceptFileDrops(tabs()->widget(2), {u".xml"_s}, [this](const QString &file) { m_unattend->load(file); }, [canEdit] { return canEdit; });

        QVBoxLayout *domain = addTab(loc("tpDomain.Text"));
        m_join = new QCheckBox(loc("chkJoinDomain.Text"));
        domain->addWidget(m_join);
        m_domain = new FieldsForm({
            Field::text("domain", caption(loc("lblDomainCaption.Text"))),
            Field::text("organizationalUnit", caption(loc("lblOuCaption.Text"))),
            Field::text("user", caption(loc("lblUserCaption.Text"))),
            Field::choice("joinRights", caption(loc("lblJoinRightsCaption.Text")),
                          {{u"JoinOnly"_s, Dialogs::plain(loc("rbJoinOnly.Text"))}, {u"Full"_s, Dialogs::plain(loc("rbFullRights.Text"))}}),
        });
        domain->addWidget(m_domain);
        m_directory = new FieldsForm({
            Field::info("sync", caption(loc("lblSyncCaption.Text")), {}),
            Field::info("dn", caption(loc("lblDnCaption.Text")), {}),
            Field::info("error", caption(loc("lblDirectoryErrorCaption.Text")), {}),
        });
        domain->addWidget(m_directory);
        domain->addStretch(1);
        addSettingsTab(loc("tpAllSettings.Text"), loc("btnCopyJson.Text"));

        for (FieldsForm *form : {m_name, m_general, m_boot, m_domain}) {
            if (!canEdit)
                form->setReadOnly();
            connect(form, &FieldsForm::changed, this, [this] { markDirty(); });
        }
        m_join->setEnabled(canEdit);
        connect(m_unattend, &UnattendOption::changed, this, [this] { markDirty(); });
        connect(m_join, &QCheckBox::toggled, this, [this](bool join) {
            m_domain->setEnabled(join);
            markDirty();
        });
        showComputer(computer);
        if (unattend)
            tabs()->setCurrentIndex(2);
        QTimer::singleShot(0, this, [this] { spawn(loadImages()); });
    }

protected:
    bool isDirty() const override { return m_dirty; }

    Task<> save() override
    {
        if (m_name->text("name").isEmpty())
            throw AppError(loc("EnterNameComputer.Message"));
        const QString path = "api/computers/"_L1 + str(m_computer, "id");
        Json request = m_name->toJson();
        for (const FieldsForm *form : {m_general, m_boot, m_domain}) {
            const Json values = form->toJson();
            for (auto it = values.begin(); it != values.end(); ++it)
                request.insert(it.key(), it.value());
        }
        const QString image = m_boot->text("installImageId");
        request.insert(u"installImageId"_s, image.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(image.toInt()));
        request.insert(u"joinDomain"_s, m_join->isChecked());
        // The server replaces the whole computer, so a file that stays has to be sent again.
        QString xml;
        if (m_unattend->isUsed()) {
            xml = m_unattend->xml();
            if (xml.isEmpty() && flag(m_computer, "hasClientUnattend"))
                xml = co_await m_api.getXml(path + "/unattend"_L1);
            if (xml.isEmpty())
                throw AppError(loc("SelectClientUnattendFileComputer.Message"));
        }
        request.insert(u"clientUnattend"_s, orNull(xml));
        showComputer(co_await m_api.put(path, request));
    }

private:
    void markDirty()
    {
        if (m_filling)
            return;
        m_dirty = true;
        updateApply();
    }

    Task<> loadImages()
    {
        try {
            m_images = co_await m_api.getList(u"api/images"_s);
            m_imagesLoaded = true;
        } catch (const std::exception &e) {
            messages()->showMessage(loc.f("InstallImagesCouldNotRead.Message", describeError(e)), MessageBar::Error);
            co_return;
        }
        std::sort(m_images.begin(), m_images.end(), [](const Json &a, const Json &b) { return imageTitle(a).localeAwareCompare(imageTitle(b)) < 0; });
        const QScopedValueRollback filling(m_filling, true);
        showBoot(m_boot->toJson());
    }

    static QString imageTitle(const Json &image) { return str(image, "groupName") + ": "_L1 + str(image, "name"); }

    void showBoot(const Json &values)
    {
        const QString current = str(values, "installImageId");
        Choices images;
        bool known = current.isEmpty();
        for (const Json &image : std::as_const(m_images)) {
            images.append({str(image, "id"), imageTitle(image)});
            known = known || str(image, "id") == current;
        }
        if (!known)
            images.append({current, loc(m_imagesLoaded ? "ImageNoLongerExists.Message" : "Loading.Message")});
        m_boot->setFields({
            Field::text("referralServer", caption(loc("lblReferralCaption.Text")), str(values, "referralServer")),
            Field::text("bootProgram", caption(loc("lblBootProgramCaption.Text")), str(values, "bootProgram")),
            Field::text("bootImagePath", caption(loc("lblBootImageCaption.Text")), str(values, "bootImagePath")),
            Field::text("imageGroup", caption(loc("lblImageGroupCaption.Text")), str(values, "imageGroup")),
            Field::choice("installImageId", caption(loc("lblInstallImageCaption.Text")), images, current, loc("None.Label")),
        });
        if (!canEdit())
            m_boot->setReadOnly();
    }

    void showComputer(const Json &computer)
    {
        m_computer = computer;
        const QScopedValueRollback filling(m_filling, true);
        setWindowTitle(loc.f("Properties.Label", str(computer, "name")));
        m_name->setValue("name", str(computer, "name"));
        for (const char *name : {"macAddress", "smbiosGuid", "architecture", "description"})
            m_general->setValue(name, str(computer, name));
        const QString origin = str(computer, "origin");
        m_state->setValue("origin", origin == "Prestaged"_L1             ? loc("Prestaged.Label")
                                        : origin == "Approved"_L1        ? loc("ApprovedPendingDevice.Label")
                                        : origin == "ActiveDirectory"_L1 ? loc("ActiveDirectory.Label")
                                                                         : origin);
        m_state->setValue("lastSeen", has(computer, "lastSeenUtc") ? formatLongDate(when(computer, "lastSeenUtc")) : loc("Never.Label"));
        m_state->setValue("created", formatLongDate(when(computer, "createdUtc")));
        m_state->setValue("modified", formatLongDate(when(computer, "modifiedUtc")));
        showBoot(computer);
        m_unattend->show(flag(computer, "hasClientUnattend"), loc("StoredServer.Label"));
        m_join->setChecked(flag(computer, "joinDomain"));
        m_domain->setEnabled(m_join->isChecked());
        for (const char *name : {"domain", "organizationalUnit", "user"})
            m_domain->setValue(name, str(computer, name));
        m_domain->setValue("joinRights", sameText(str(computer, "joinRights"), u"Full"_s) ? u"Full"_s : u"JoinOnly"_s);
        const QString sync = str(computer, "directorySync");
        m_directory->setValue("sync", loc(sync == "InSync"_L1 ? "Sync.Label" : sync == "Failed"_L1 ? "Failed.Label" : "NotApplicable.Label"));
        m_directory->setValue("dn", str(computer, "distinguishedName"));
        m_directory->setValue("error", str(computer, "directoryError"));
        m_directory->setFieldVisible("error", !str(computer, "directoryError").isEmpty());
        showSettings(computer);
        m_dirty = false;
        updateApply();
    }

    Api &m_api;
    Json m_computer;
    JsonList m_images;
    bool m_imagesLoaded = false;
    bool m_filling = false;
    bool m_dirty = false;
    FieldsForm *m_name;
    FieldsForm *m_general;
    FieldsForm *m_state;
    FieldsForm *m_boot;
    UnattendOption *m_unattend;
    QCheckBox *m_join;
    FieldsForm *m_domain;
    FieldsForm *m_directory;
};

class ApproveDialog : public BatchDialog
{
    static constexpr Loc loc{"DeviceApproveDialog"};

    static QString title(const JsonList &devices, bool all)
    {
        return all ? loc("ApproveEveryPendingDevice.Label") : devices.size() == 1 ? loc.f("ApproveRequest.Label", str(devices.first(), "requestId")) : loc.f("ApproveRequests.Label", int(devices.size()));
    }

public:
    ApproveDialog(Api &api, const JsonList &devices, bool all, QWidget *parent)
        : BatchDialog(title(devices, all), devices, parent)
        , m_api(api)
        , m_all(all)
        , m_count(int(devices.size()))
    {
        m_form = new FieldsForm({
            Field::text("name", loc("lblComputerName.Text"), {}, loc("NamedNamingPolicy.Label")),
            Field::text("user", loc("lblUser.Text"), {}, loc("ComputerNameJoinRights.Message")),
            Field::choice("joinRights", loc("lblJoinRights.Text"), describeAll("JoinRights", Values::JoinRights), {}, loc("ServerDefault.Label")),
            Field::choice("joinDomain", loc("lblJoinDomain.Text"), {{u"true"_s, loc("Yes.Label")}, {u"false"_s, loc("No.Label")}}, {}, loc("ServerDefault.Label")),
            Field::text("domain", loc("lblDomain.Text")),
            Field::text("organizationalUnit", loc("lblOrganizationalUnit.Text")),
            Field::text("referralServer", loc("lblReferralServer.Text")),
            Field::text("bootProgram", loc("lblBootProgram.Text")),
            Field::text("bootImagePath", loc("lblBootImagePath.Text")),
            Field::text("imageGroup", loc("lblImageGroup.Text")),
            Field::text("message", loc("lblMessage.Text")),
        });
        m_form->setFieldEnabled("name", devices.size() == 1);
        body()->addWidget(m_form);
        body()->addWidget(moreButton(loc("lnkMore.Text"), m_form, {"joinRights", "joinDomain", "domain", "organizationalUnit", "referralServer", "bootProgram", "bootImagePath", "imageGroup"}, this), 0, Qt::AlignLeft);
        body()->addStretch(1);
        setSubmitButton(loc("btnOk.Text"));
    }
    QString message;

protected:
    Task<> submit() override
    {
        Json request = m_form->toJson();
        const QString join = m_form->text("joinDomain");
        request.insert(u"joinDomain"_s, join.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(join == "true"_L1));
        if (m_all) {
            const JsonList approved = toList(co_await m_api.client().post(u"api/pending-devices/approve-all"_s, request));
            message = loc.f("ApprovedDeviceS.Message", int(approved.size()));
            co_return;
        }
        const auto work = [this, request](Json device) -> Task<> { co_await m_api.post("api/pending-devices/"_L1 + str(device, "requestId") + "/approve"_L1, request); };
        co_await runAll(work, [](const Json &d) { return loc.f("Request.Label", str(d, "requestId")); });
        message = m_count == 1 ? loc("RequestApproved.Message") : loc.f("RequestsApproved.Message", m_count);
    }

private:
    Api &m_api;
    bool m_all;
    int m_count;
    FieldsForm *m_form;
};

class RejectDialog : public BatchDialog
{
    static constexpr Loc loc{"DeviceRejectDialog"};

public:
    RejectDialog(Api &api, const JsonList &devices, QWidget *parent)
        : BatchDialog(devices.size() == 1 ? loc.f("RejectRequest.Label", str(devices.first(), "requestId")) : loc.f("RejectRequests.Label", int(devices.size())), devices, parent)
        , m_api(api)
        , m_form(new FieldsForm({Field::text("message", loc(devices.size() == 1 ? "lblMessage.Text" : "MessageClients.Label"))}))
    {
        body()->addWidget(m_form);
        setSubmitButton(loc("btnOk.Text"));
    }

protected:
    Task<> submit() override
    {
        const Json request = m_form->toJson();
        const auto work = [this, request](Json device) -> Task<> { co_await m_api.post("api/pending-devices/"_L1 + str(device, "requestId") + "/reject"_L1, request); };
        co_await runAll(work, [](const Json &d) { return loc.f("Request.Label", str(d, "requestId")); });
    }

private:
    Api &m_api;
    FieldsForm *m_form;
};
}

bool showComputerProperties(QWidget *parent, Api &api, const Json &computer, bool isAdmin, bool unattend)
{
    return ComputerProperties(api, computer, isAdmin, unattend, parent).run();
}

BatchResult deleteComputers(QWidget *parent, Api &api, const JsonList &computers)
{
    return DeleteComputersDialog(api, computers, parent).run();
}

BatchResult approveDevices(QWidget *parent, Api &api, const JsonList &devices, bool all, QString *message)
{
    ApproveDialog dialog(api, devices, all, parent);
    const BatchResult result = dialog.run();
    *message = dialog.message;
    return result;
}

BatchResult rejectDevices(QWidget *parent, Api &api, const JsonList &devices)
{
    return RejectDialog(api, devices, parent).run();
}
