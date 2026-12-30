#include "common.h"

#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QUuid>

using namespace Qt::StringLiterals;

namespace
{
constexpr Loc loc("ComputerAddWizard");

class ComputerWizard : public WizardDialog
{
    enum PageIndex { Identity, Domain, Deployment, Unattend, Review, Done };

public:
    ComputerWizard(Api &api, QWidget *parent)
        : WizardDialog(loc("Form.Text"), u"computer"_s, parent)
        , m_api(api)
    {
        Choices architectures;
        for (const QString &architecture : Values::Architectures)
            architectures.append({architecture, architecture});

        QVBoxLayout *identity = addPage(loc("IdentifyComputer.Label"), loc("ChooseNameHowSDSRecognizes.Message"));
        identity->addWidget(makeLabel(loc("lblIdentityIntro.Text")));
        m_identity = new FieldsForm({
            Field::text("name", loc("Name.Label"), {}, loc("lblName.Text")),
            Field::text("macAddress", loc("lblMacAddress.Text"), {}, u"00-11-22-33-44-55"_s),
            Field::text("smbiosGuid", loc("SMBIOSGUID.Label"), {}, u"00000000-0000-0000-0000-000000000000"_s),
            Field::choice("architecture", loc("lblArchitecture.Text"), architectures, {}, loc("Any.Label")),
            Field::text("description", loc("lblDescription.Text")),
        });
        identity->addWidget(m_identity);
        identity->addStretch(1);

        QVBoxLayout *domain = addPage(loc("lblDomain.Text"), loc("ChooseWhetherComputerJoinsDomain.Message"));
        m_join = new QCheckBox(loc("chkJoinDomain.Text"));
        m_join->setChecked(true);
        domain->addWidget(m_join);
        m_domain = new FieldsForm({
            Field::text("domain", loc("lblDomain.Text"), {}, loc("ExampleContosoCom.Label")),
            Field::text("organizationalUnit", loc("OrganizationalUnit.Label"), {}, loc("ExampleOUComputersDCContoso.Message")),
            Field::text("user", loc("lblUser.Text")),
            Field::choice("joinRights", loc("lblJoinRights.Text"), describeAll("JoinRights", Values::JoinRights), u"JoinOnly"_s),
        });
        domain->addWidget(m_domain);
        domain->addWidget(makeLabel(loc("lblDomainNote.Text"), true));
        domain->addStretch(1);
        connect(m_join, &QCheckBox::toggled, this, [this](bool join) { m_domain->setFieldEnabled("domain", join); });

        QVBoxLayout *deployment = addPage(loc("BootInstallImages.Label"), loc("ChooseWhatComputerBootsWhich.Message"));
        deployment->addWidget(makeLabel(loc("lblDeploymentNote.Text")));
        m_boot = new FieldsForm({
            Field::text("referralServer", loc("lblReferralServer.Text")),
            Field::text("bootProgram", loc("lblBootProgram.Text")),
            Field::text("bootImagePath", loc("lblBootImagePath.Text")),
        });
        deployment->addWidget(m_boot);
        m_images = new FieldsForm;
        deployment->addWidget(m_images);
        showImageChoices({}, {});
        deployment->addStretch(1);
        connect(m_images, &FieldsForm::changed, this, [this] {
            const QString group = m_images->text("imageGroup");
            if (group != m_shownGroup)
                // The combo box that sent this goes away with the old fields.
                QMetaObject::invokeMethod(this, [this, group] { showImageChoices(group, m_images->text("installImageId")); }, Qt::QueuedConnection);
        });

        QVBoxLayout *unattend = addPage(loc("ClientUnattend.Label"), loc("AutomateWindowsSetupComputer.Message"));
        unattend->addWidget(makeLabel(loc("lblUnattendIntro.Text")));
        m_unattend = new UnattendPicker(loc, "SelectClientUnattend.Label", [this](const QString &text) {
            if (text.isEmpty())
                messages()->clear();
            else
                messages()->showMessage(text, MessageBar::Error);
        });
        unattend->addWidget(m_unattend);
        unattend->addStretch(1);
        acceptFileDrops(unattend->parentWidget(), {u".xml"_s}, [this](const QString &file) { m_unattend->load(file); });

        QVBoxLayout *review = addPage(loc("ReadyAddComputer.Label"), loc("ReviewYourChoices.Message"));
        review->addWidget(makeLabel(loc("lblReview.Text")));
        m_summary = summaryView();
        review->addWidget(m_summary, 1);

        QVBoxLayout *done = addPage(loc("lblDoneTitle.Text"), {});
        m_done = makeLabel();
        done->addWidget(m_done);
        m_another = new QCheckBox(loc("chkAddAnother.Text"));
        done->addWidget(m_another);
        done->addStretch(1);
        connect(m_another, &QCheckBox::toggled, this, [this] { updateButtons(); });
        showPage(Identity);
    }
    bool added = false;

protected:
    Task<int> leave(int page) override
    {
        switch (page) {
        case Identity:
            co_await checkIdentity();
            co_return Domain;
        case Domain:
            co_await loadImages();
            co_return Deployment;
        case Deployment:
            co_return Unattend;
        case Unattend:
            m_summary->setPlainText(summary());
            co_return Review;
        case Review:
            co_await add();
            co_return Done;
        default:
            if (!m_another->isChecked())
                co_return -1;
            for (const char *name : {"name", "macAddress", "smbiosGuid", "description"})
                m_identity->setValue(name, QString());
            co_return Identity;
        }
    }
    int previousPage(int page) const override { return page == Done ? -1 : page - 1; }
    QString nextText(int page) const override
    {
        return page == Review ? loc("Add.Label") : page == Done && !m_another->isChecked() ? loc("Finish.Label") : QString();
    }
    void entered(int page) override
    {
        if (page == Identity)
            m_identity->input("name")->setFocus();
    }

private:
    Task<> checkIdentity()
    {
        const auto refuse = [this](const char *field, const QString &problem) {
            m_identity->input(field)->setFocus();
            throw AppError(problem);
        };
        static const QRegularExpression pattern(u"^(?=.*[A-Za-z-])[A-Za-z0-9-]{1,15}$"_s);
        const QString name = m_identity->text("name");
        if (name.isEmpty())
            refuse("name", loc("EnterComputerName.Message"));
        if (!pattern.match(name).hasMatch())
            refuse("name", loc("ComputerNameCanHaveUp.Message"));
        const QString typedMac = m_identity->text("macAddress");
        const QString mac = normalizeMac(typedMac);
        if (!typedMac.isEmpty() && mac.isEmpty())
            refuse("macAddress", loc("MACAddressMustHave12.Message"));
        const QString typedGuid = m_identity->text("smbiosGuid");
        const QUuid guid = QUuid::fromString(typedGuid);
        if (!typedGuid.isEmpty()) {
            static const QRegularExpression empty(u"^[{(]?(0+-)+0+[)}]?$"_s);
            if (guid.isNull() && !empty.match(typedGuid).hasMatch())
                refuse("smbiosGuid", loc("SMBIOSGUIDMustLookLike.Message"));
            if (guid.isNull() || guid == QUuid(0xffffffff, 0xffff, 0xffff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff))
                refuse("smbiosGuid", loc("SMBIOSGUIDDoesNotIdentify.Message"));
        }
        if (mac.isEmpty() && guid.isNull())
            refuse("macAddress", loc("EnterMACAddressSMBIOSGUID.Message"));
        const JsonList others = co_await m_api.getList(u"api/computers"_s);
        for (const Json &other : others) {
            const QString otherName = str(other, "name");
            if (sameText(otherName, name))
                refuse("name", loc.f("SDSAlreadyHasComputerNamed.Message", otherName));
            if (!mac.isEmpty() && normalizeMac(str(other, "macAddress")) == mac)
                refuse("macAddress", loc.f("AlreadyUsesMACAddress.Message", otherName));
            if (!guid.isNull() && QUuid::fromString(str(other, "smbiosGuid")) == guid)
                refuse("smbiosGuid", loc.f("AlreadyUsesSMBIOSGUID.Message", otherName));
        }
    }

    Task<> loadImages()
    {
        if (m_imagesLoaded)
            co_return;
        try {
            m_groups = co_await m_api.getList(u"api/image-groups"_s);
            m_allImages = co_await m_api.getList(u"api/images"_s);
            m_imagesLoaded = true;
        } catch (const std::exception &e) {
            // The page can be filled in without them.
            m_imageProblem = loc.f("ImageGroupsCouldNotRead.Message", describeError(e));
        }
        showImageChoices(m_images->text("imageGroup"), m_images->text("installImageId"));
        if (!m_imageProblem.isEmpty())
            QTimer::singleShot(0, this, [this] { messages()->showMessage(std::exchange(m_imageProblem, {}), MessageBar::Warning); });
    }

    void showImageChoices(const QString &group, const QString &image)
    {
        m_shownGroup = group;
        Choices groups;
        for (const Json &g : std::as_const(m_groups))
            groups.append({str(g, "name"), str(g, "name")});
        Choices images;
        bool known = false;
        for (const Json &i : std::as_const(m_allImages)) {
            if (!group.isEmpty() && !sameText(str(i, "groupName"), group))
                continue;
            images.append({str(i, "id"), group.isEmpty() ? str(i, "groupName") + ": "_L1 + str(i, "name") : str(i, "name")});
            known = known || str(i, "id") == image;
        }
        m_images->setFields({Field::choice("imageGroup", loc("lblImageGroup.Text"), groups, group, loc("AllGroups.Label")),
                             Field::choice("installImageId", loc("lblInstallImage.Text"), images, known ? image : QString(), loc("None.Label"))});
    }

    QString summary() const
    {
        QStringList lines;
        const auto add = [&lines](const char *caption, const QString &value) {
            if (!value.isEmpty())
                lines << loc(caption) + ": "_L1 + value;
        };
        const auto orElse = [](const QString &value, const char *key) { return value.isEmpty() ? loc(key) : value; };
        add("Name.Label", m_identity->text("name").toUpper());
        add("lblMacAddress.Text", m_identity->text("macAddress"));
        add("SMBIOSGUID.Label", m_identity->text("smbiosGuid"));
        add("lblArchitecture.Text", orElse(m_identity->text("architecture"), "Any2.Label"));
        add("Description.Label", m_identity->text("description"));
        lines << QString();
        add("JoinDomain.Label", m_join->isChecked() ? orElse(m_domain->text("domain"), "YesDefaultDomainServer.Message") : loc("No.Label"));
        add("OrganizationalUnit.Label", m_domain->text("organizationalUnit"));
        if (const QString user = m_domain->text("user"); !user.isEmpty())
            add("MayDeployed.Label", u"%1 (%2)"_s.arg(user, describe("JoinRights", m_domain->text("joinRights"))));
        lines << QString();
        add("lblReferralServer.Text", m_boot->text("referralServer"));
        add("lblBootProgram.Text", m_boot->text("bootProgram"));
        add("BootImage.Label", m_boot->text("bootImagePath"));
        add("ImageGroup.Label", orElse(m_images->text("imageGroup"), "AllGroups2.Label"));
        for (const Json &image : m_allImages) {
            if (str(image, "id") == m_images->text("installImageId"))
                add("PreselectedImage.Label", str(image, "groupName") + ": "_L1 + str(image, "name"));
        }
        add("ClientUnattend.Label", loc(m_unattend->xml().isEmpty() ? "OneServer.Label" : "SpecificComputer.Label"));
        return lines.join(u'\n');
    }

    Task<> add()
    {
        Json request = m_identity->toJson();
        for (const FieldsForm *form : {m_domain, m_boot, m_images}) {
            const Json values = form->toJson();
            for (auto it = values.begin(); it != values.end(); ++it)
                request.insert(it.key(), it.value());
        }
        request.insert(u"joinDomain"_s, m_join->isChecked());
        if (!m_join->isChecked())
            request.insert(u"domain"_s, QJsonValue::Null);
        const QString image = m_images->text("installImageId");
        request.insert(u"installImageId"_s, image.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(image.toInt()));
        request.insert(u"clientUnattend"_s, orNull(m_unattend->xml()));
        const Json computer = co_await m_api.post(u"api/computers"_s, request);
        added = true;

        const QString name = has(computer, "name") ? str(computer, "name") : m_identity->text("name").toUpper();
        const QString sync = str(computer, "directorySync");
        const bool failed = sync == "Failed"_L1;
        setLabelColor(m_done, failed ? Theme::warn() : QColor());
        m_done->setText(failed ? loc.f("WasAddedSDSButNot.Message", name, str(computer, "directoryError"), u"\n"_s)
                               : loc.f("WasAddedSDSWillRecognize.Message", name, sync == "InSync"_L1 ? loc("SDSActiveDirectory.Label") : QString()));
        m_another->setChecked(false);
    }

    Api &m_api;
    JsonList m_groups;
    JsonList m_allImages;
    bool m_imagesLoaded = false;
    QString m_imageProblem;
    QString m_shownGroup;
    FieldsForm *m_identity;
    QCheckBox *m_join;
    FieldsForm *m_domain;
    FieldsForm *m_boot;
    FieldsForm *m_images;
    UnattendPicker *m_unattend;
    QPlainTextEdit *m_summary;
    QLabel *m_done;
    QCheckBox *m_another;
};
}

bool addComputerWizard(QWidget *parent, Api &api)
{
    ComputerWizard wizard(api, parent);
    wizard.exec();
    return wizard.added;
}
