#include "common.h"

#include "pages/pages.h"

#include <QComboBox>
#include <QDesktopServices>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QTabWidget>
#include <QTimer>
#include <QUrl>

using namespace Qt::StringLiterals;

namespace
{
/// Properties that only show something.
class ViewDialog : public PropertiesDialog
{
public:
    using PropertiesDialog::PropertiesDialog;

protected:
    bool isDirty() const override { return false; }
    Task<> save() override { co_return; }
};

class PendingDeviceDialog : public ViewDialog
{
    static constexpr Loc loc{"PendingDevicePropertiesDialog"};

public:
    PendingDeviceDialog(const Json &device, QWidget *parent)
        : ViewDialog(loc.f("RequestProperties.Label", str(device, "requestId")), false, parent)
    {
        const auto info = [](const char *key, const QString &value) { return Field::info(key, caption(loc(key)), value); };
        QVBoxLayout *general = addTab(loc("tpGeneral.Text"));
        general->addWidget(new FieldsForm({
            info("lblRequestId.Text", str(device, "requestId")),
            info("lblReportedName.Text", str(device, "reportedName")),
            info("lblMacAddress.Text", str(device, "macAddress")),
            info("lblSmbiosGuid.Text", str(device, "smbiosGuid")),
            info("lblArchitecture.Text", str(device, "architecture")),
            info("lblIpAddress.Text", str(device, "ipAddress")),
            info("lblFirstSeen.Text", formatDate(when(device, "firstSeenUtc"))),
            info("lblLastSeen.Text", formatDate(when(device, "lastSeenUtc"))),
        }));
        general->addStretch(1);
        QVBoxLayout *approval = addTab(loc("tpApproval.Text"));
        approval->addWidget(new FieldsForm({
            info("lblStatus.Text", describe("PendingStatus", str(device, "status"))),
            info("lblDecided.Text", formatDate(when(device, "decidedUtc"))),
            info("lblDecidedBy.Text", str(device, "decidedBy")),
            info("lblMessage.Text", str(device, "message")),
            info("lblComputerId.Text", str(device, "computerId")),
        }));
        approval->addStretch(1);
        addSettingsTab(loc("tpAllSettings.Text"), loc("btnCopyJson.Text"));
        showSettings(device);
    }
};

class JobsDialog : public ViewDialog
{
    static constexpr Loc loc{"JobPropertiesDialog"};

public:
    JobsDialog(Api &api, const JsonList &jobs, QWidget *parent)
        : ViewDialog({}, false, parent)
        , m_api(api)
        , m_jobs(jobs)
    {
        const auto info = [](const char *key) { return Field::info(key, caption(loc(key)), {}); };
        QVBoxLayout *general = addTab(loc("tpGeneral.Text"));
        m_form = new FieldsForm({info("lblType.Text"), info("lblDescription.Text"), info("lblStatus.Text"), info("lblStage.Text"), info("lblRequestedBy.Text"), info("lblCreated.Text"),
                                 info("lblStarted.Text"), info("lblCompleted.Text"), info("lblDuration.Text"), info("lblJobId.Text")});
        general->addWidget(m_form);
        m_error = makeLabel();
        setLabelColor(m_error, Theme::bad());
        general->addWidget(m_error);
        general->addStretch(1);
        m_result = summaryView();
        addTab(loc("tpResult.Text"))->addWidget(m_result);
        addSettingsTab(loc("tpAllSettings.Text"), loc("btnCopyJson.Text"));
        m_previous = buttons()->addButton(Dialogs::plain(Loc("LinuxShell")("Previous.Label")), QDialogButtonBox::ActionRole);
        m_next = buttons()->addButton(Dialogs::plain(Loc("LinuxShell")("Next.Label")), QDialogButtonBox::ActionRole);
        m_previous->setIcon(Theme::icon(u"go-previous"_s));
        m_next->setIcon(Theme::icon(u"go-next"_s));
        m_previous->setVisible(jobs.size() > 1);
        m_next->setVisible(jobs.size() > 1);
        connect(m_previous, &QPushButton::clicked, this, [this] { go(-1); });
        connect(m_next, &QPushButton::clicked, this, [this] { go(1); });
        showJob();
        spawn(follow());
    }

private:
    void go(int step)
    {
        m_index += step;
        showJob();
    }

    Task<> follow()
    {
        for (;;) {
            co_await delay(2000);
            const qsizetype index = m_index;
            if (isFinished(m_jobs.at(index)))
                continue;
            try {
                const Json job = co_await m_api.job(str(m_jobs.at(index), "id"));
                if (job.isEmpty())
                    continue;
                m_jobs[index] = job;
                if (index == m_index)
                    showJob();
            } catch (const std::exception &e) {
                qWarning("The job could not be read: %s", e.what());
            }
        }
    }

    void showJob()
    {
        const Json job = m_jobs.at(m_index);
        const QString type = str(job, "type");
        const QString kind = Localizer::contains(u"Values"_s, "JobType."_L1 + type) ? describe("JobType", type) : words(type);
        setWindowTitle(m_jobs.size() > 1 ? loc.f("Properties.Label", kind, int(m_index + 1), int(m_jobs.size())) : loc.f("Properties2.Label", kind));
        m_previous->setEnabled(m_index > 0);
        m_next->setEnabled(m_index < m_jobs.size() - 1);
        const QString status = describe("JobStatus", str(job, "status"));
        m_form->setValue("lblType.Text", kind);
        m_form->setValue("lblDescription.Text", str(job, "description"));
        m_form->setValue("lblStatus.Text", isFinished(job) ? status : status + ", "_L1 + describeJobProgress(job));
        Theme::setTextColor(m_form->input("lblStatus.Text"), jobStatusColor(job), QPalette::Text);
        m_form->setValue("lblStage.Text", str(job, "stage"));
        m_form->setFieldVisible("lblStage.Text", !str(job, "stage").isEmpty());
        m_form->setValue("lblRequestedBy.Text", str(job, "requestedBy"));
        m_form->setValue("lblCreated.Text", formatDate(when(job, "createdUtc")));
        m_form->setValue("lblStarted.Text", has(job, "startedUtc") ? formatDate(when(job, "startedUtc")) : loc("NotYet.Label"));
        m_form->setValue("lblCompleted.Text", has(job, "completedUtc") ? formatDate(when(job, "completedUtc")) : loc("NotYet.Label"));
        m_form->setValue("lblDuration.Text", duration(job));
        m_form->setValue("lblJobId.Text", str(job, "id"));
        const QString error = str(job, "error");
        m_error->setText(error.isEmpty() ? QString() : caption(loc("lblError.Text")) + ": "_L1 + error);
        m_error->setVisible(!error.isEmpty());

        const QJsonValue result = jobResult(job);
        const QString text = describeResult(job, result);
        if (m_result->toPlainText() != text)
            m_result->setPlainText(text);
        Json all = job;
        if (!result.isNull()) {
            all.remove(u"resultJson"_s);
            all.insert(u"result"_s, result);
        }
        showSettings(all);
    }

    static QString duration(const Json &job)
    {
        if (!has(job, "startedUtc"))
            return loc("NotStarted.Label");
        const qint64 seconds = when(job, "startedUtc").secsTo(has(job, "completedUtc") ? when(job, "completedUtc") : QDateTime::currentDateTimeUtc());
        if (seconds < 1)
            return loc("LessThanSecond.Label");
        if (seconds < 60)
            return u"%1 s"_s.arg(seconds);
        if (seconds < 3600)
            return loc.f("MinS.Label", seconds / 60, seconds % 60);
        return loc.f("HMin.Label", seconds / 3600, seconds / 60 % 60);
    }

    /// "driversImported" as "Drivers imported".
    static QString words(const QString &name)
    {
        static const QRegularExpression border(u"(?<=[a-z0-9])(?=[A-Z])"_s);
        static const QStringList capitals{u"wds"_s, u"id"_s, u"guid"_s, u"inf"_s};
        QStringList parts = name.split(border, Qt::SkipEmptyParts);
        parts.removeAll(u"Utc"_s);
        if (parts.isEmpty())
            return loc("Job.Label");
        for (qsizetype i = 0; i < parts.size(); ++i) {
            QString &part = parts[i];
            if (capitals.contains(part, Qt::CaseInsensitive))
                part = part.toUpper();
            else
                part = i == 0 ? part.first(1).toUpper() + part.sliced(1) : part.toLower();
        }
        return parts.join(u' ');
    }

    static QString firstText(const Json &entry, std::initializer_list<const char *> names)
    {
        for (const char *name : names) {
            if (const QString text = field(entry, name).toString(); !text.isEmpty())
                return text;
        }
        return {};
    }

    static void append(QStringList &lines, const QString &name, const QJsonValue &value, int level)
    {
        const QString indent(level * 4, u' ');
        if (value.isArray()) {
            const QJsonArray array = value.toArray();
            lines << indent + u"%1: %2"_s.arg(name.isEmpty() ? loc("Items.Label") : words(name)).arg(array.size());
            for (const QJsonValue &item : array) {
                const Json entry = item.toObject();
                const QString title = firstText(entry, {"displayName", "name", "inf", "file", "fileName", "path"});
                if (title.isEmpty()) {
                    append(lines, {}, item, level + 1);
                    continue;
                }
                const QString detail = firstText(entry, {"reason", "error", "folderName", "fileName"});
                lines << indent + "    "_L1 + title + (detail.isEmpty() || detail == title ? QString() : u" (%1)"_s.arg(detail));
            }
        } else if (value.isObject()) {
            if (!name.isEmpty())
                lines << indent + words(name) + u':';
            const Json object = value.toObject();
            for (auto it = object.begin(); it != object.end(); ++it)
                append(lines, it.key(), it.value(), name.isEmpty() ? level : level + 1);
        } else if (!value.isNull()) {
            QString text;
            if (value.isBool())
                text = loc(value.toBool() ? "Yes.Label" : "No.Label");
            else if (value.isDouble())
                text = name.contains("bytes"_L1, Qt::CaseInsensitive) ? formatBytes(value.toInteger()) : value.toVariant().toString();
            else
                text = name.endsWith("Utc"_L1) ? formatDate(parseTime(value.toString())) : value.toString();
            lines << indent + (name.isEmpty() ? QString() : words(name) + ": "_L1) + text;
        }
    }

    static QString describeResult(const Json &job, const QJsonValue &result)
    {
        if (result.isNull()) {
            if (const QString raw = str(job, "resultJson").trimmed(); !raw.isEmpty() && raw != "null"_L1)
                return raw;
            return loc(str(job, "status") == "Failed"_L1 ? "JobFailedHasNoResult.Message" : isFinished(job) ? "JobReportedNoResult.Message" : "ResultAppearsWhenJobEnds.Message");
        }
        QStringList lines;
        append(lines, {}, result, 0);
        return lines.join(u'\n');
    }

    Api &m_api;
    JsonList m_jobs;
    qsizetype m_index = 0;
    FieldsForm *m_form;
    QLabel *m_error;
    QPlainTextEdit *m_result;
    QPushButton *m_previous;
    QPushButton *m_next;
};

class TransmissionDialog : public AsyncDialog
{
    static constexpr Loc loc{"MulticastCreateDialog"};

public:
    TransmissionDialog(Api &api, const JsonList &images, QWidget *parent)
        : AsyncDialog(loc("Form.Text"), parent)
        , m_api(api)
        , m_images(images)
    {
        setMinimumWidth(520);
        Choices choices;
        for (const Json &image : images)
            choices.append({str(image, "id"), u"%1 / %2 (%3)"_s.arg(str(image, "groupName"), str(image, "name"), str(image, "architecture"))});
        m_form = new FieldsForm({
            Field::text("name", loc("lblTransmissionName.Text")),
            Field::choice("installImageId", loc("lblInstallImage.Text"), choices),
            Field::choice("type", loc("lblTransmissionType.Text"), {{u"AutoCast"_s, loc("WhenFirstClientAsksImage.Message")}, {u"ScheduledCast"_s, loc("NumberClientsTimeScheduledCast.Message")}}),
            Field::number("startClientThreshold", loc("lblStartClientThreshold.Text")),
            Field::dateTime("startTimeUtc", loc("lblStartTime.Text")),
        });
        body()->addWidget(m_form);
        body()->addStretch(1);
        setSubmitButton(loc("btnOk.Text"));
        update();
        connect(m_form, &FieldsForm::changed, this, [this] { update(); });
    }

protected:
    Task<> submit() override
    {
        Json request = m_form->toJson();
        request.insert(u"installImageId"_s, m_form->text("installImageId").toInt());
        if (!isScheduled()) {
            request.insert(u"startClientThreshold"_s, QJsonValue::Null);
            request.insert(u"startTimeUtc"_s, QJsonValue::Null);
        }
        co_await m_api.post(u"api/multicast"_s, request);
    }

private:
    bool isScheduled() const { return m_form->text("type") == "ScheduledCast"_L1; }

    void update()
    {
        m_form->setFieldVisible("startClientThreshold", isScheduled());
        m_form->setFieldVisible("startTimeUtc", isScheduled());
        // The name follows the image until the user types another one.
        const QString image = m_form->text("installImageId");
        if (image == m_shownImage || m_form->text("name") != m_suggested)
            return;
        m_shownImage = image;
        for (const Json &i : std::as_const(m_images)) {
            if (str(i, "id") == image) {
                m_suggested = str(i, "name").trimmed();
                m_form->setValue("name", m_suggested);
            }
        }
    }

    Api &m_api;
    JsonList m_images;
    FieldsForm *m_form;
    QString m_suggested;
    QString m_shownImage;
};
}

void showPendingDevice(QWidget *parent, const Json &device)
{
    PendingDeviceDialog(device, parent).exec();
}

void showJobs(QWidget *parent, Api &api, const JsonList &jobs)
{
    if (!jobs.isEmpty())
        JobsDialog(api, jobs, parent).exec();
}

bool createTransmission(QWidget *parent, Api &api, const JsonList &images)
{
    return TransmissionDialog(api, images, parent).exec() == QDialog::Accepted;
}

void showAbout(QWidget *parent)
{
    static constexpr Loc loc("AboutDialog");
    static constexpr Loc own("LinuxShell");
    QDialog dialog(parent);
    dialog.setWindowTitle(loc("Form.Text"));
    dialog.setMinimumWidth(560);
    auto *layout = new QVBoxLayout(&dialog);
    auto *header = new QHBoxLayout;
    auto *picture = new QLabel;
    picture->setPixmap(QIcon(u":/data/sdsman-qt-256.png"_s).pixmap(96));
    header->addWidget(picture);
    auto *texts = new QVBoxLayout;
    auto *name = makeLabel(loc("lblName.Text") + u' ' + loc("lblNameEnd.Text"));
    name->setFont(Theme::scaled(1.5));
    texts->addStretch(1);
    texts->addWidget(name);
    texts->addWidget(makeLabel(loc.f("Version.Label", QStringLiteral(APP_VERSION)) + " - Qt "_L1 + QString::fromLatin1(qVersion())));
    texts->addWidget(makeLabel(own("About.Message"), true));
    texts->addWidget(makeLabel(u"© 2027 CodingWonders Software"_s, true));
    texts->addStretch(1);
    header->addLayout(texts, 1);
    layout->addLayout(header);

    auto *tabs = new QTabWidget;
    const auto addText = [tabs](const QString &title, const QString &text) {
        auto *view = summaryView();
        view->setPlainText(text);
        tabs->addTab(view, title);
    };
    const auto sentence = [](const QString &text) { return text.left(1).toUpper() + text.mid(1).toLower(); };
    addText(sentence(loc("lnkCredits.Text")), own("Credits.Message"));
    addText(sentence(loc("lnkLicenses.Text")), own("Licenses.Message"));
    layout->addWidget(tabs, 1);

    auto *links = new QHBoxLayout;
    links->addStretch(1);
    for (const auto &[key, title, address] : {std::tuple{"btnGitHub.AccessibleName", u"GitHub"_s, u"https://github.com/CodingWonders/SDSMAN"_s},
                                              std::tuple{"btnWebsite.AccessibleName", u"CodingWonders"_s, u"https://codingwonders.github.io"_s},
                                              std::tuple{"btnForum.AccessibleName", u"My Digital Life"_s, u"https://forums.mydigitallife.net/threads/discussion-dismtools.87263/"_s},
                                              std::tuple{"btnDiscord.AccessibleName", u"Discord"_s, u"https://discord.gg/5TxEmKXNwu"_s}}) {
        auto *button = new QPushButton(Theme::icon(u"internet-web-browser internet-services"_s), title);
        button->setFlat(true);
        button->setAutoDefault(false);
        button->setToolTip(loc(key));
        button->setAccessibleName(loc(key));
        const QString link = address;
        QObject::connect(button, &QPushButton::clicked, &dialog, [&dialog, link] {
            if (!QDesktopServices::openUrl(QUrl(link)))
                Dialogs::error(&dialog, dialog.windowTitle(), loc.f("CouldNotOpen.Label", link, QString()));
        });
        links->addWidget(button);
    }
    links->addStretch(1);
    layout->addLayout(links);
    auto *buttons = new QDialogButtonBox;
    QPushButton *ok = buttons->addButton(loc("btnOK.Text"), QDialogButtonBox::AcceptRole);
    ok->setDefault(true);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    layout->addWidget(buttons);
    dialog.exec();
}
