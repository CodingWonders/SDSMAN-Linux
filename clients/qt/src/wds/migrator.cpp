#include "migrator.h"

#include "core/format.h"
#include "core/localizer.h"

#include <QUuid>

using namespace Qt::StringLiterals;

namespace
{
constexpr Loc loc("WdsMigrator");

qint64 numOr(const Json &object, const char *key, qint64 missing)
{
    return has(object, key) ? num(object, key) : missing;
}

QString sdsArchitecture(const QString &wds)
{
    const QString name = wds.toLower();
    if (name == "x64"_L1 || name == "amd64"_L1)
        return u"amd64"_s;
    return name == "x86"_L1 || name == "arm64"_L1 ? name : QString();
}

/// The spelling of SDS for a type of filter; empty when SDS does not have it.
QString knownType(const QStringList &types, const QString &type)
{
    for (const QString &known : types) {
        if (sameText(known, type))
            return known;
    }
    return {};
}

void mustSucceed(const Json &job, const char *key)
{
    if (!succeeded(job))
        throw AppError(has(job, "error") ? str(job, "error") : loc.f(key, describe("JobStatus", str(job, "status"))));
}

void copyText(Json &target, const char *to, const Json &source, const char *from)
{
    if (!str(source, from).trimmed().isEmpty())
        target.insert(QLatin1StringView(to), field(source, from));
}
}

namespace Wds
{
bool flagOr(const Json &object, const char *key, bool missing)
{
    return has(object, key) ? flag(object, key) : missing;
}

QString describeFilters(const JsonList &filters)
{
    QStringList texts;
    for (const Json &filter : filters) {
        const QString policy = str(filter, "policy");
        texts << describe("FilterType", str(filter, "type")) + u' ' + (policy == "Exclude"_L1 ? u"\u2260"_s : policy == "Include"_L1 ? u"="_s : policy) + u' ' + strs(filter, "values").join(", "_L1);
    }
    return texts.isEmpty() ? QString() : Loc("WdsMigrationWizard").f("Filters.Label", texts.join("; "_L1));
}

Migrator::Migrator(Api &api, const Json &inventory, const Choices &choices, const CancelToken &token, QObject *parent)
    : QObject(parent)
    , m_api(api)
    , m_inventory(inventory)
    , m_choices(choices)
    , m_token(token)
{
}

Task<Summary> Migrator::run()
{
    struct Stage {
        bool isWanted;
        const char *title;
        Task<> (Migrator::*work)();
    };
    QList<Stage> stages{
        {m_choices.settings, "ServerSettings.Label", &Migrator::migrateSettings},
        {m_choices.unattend, "ClientUnattendFiles.Label", &Migrator::migrateUnattend},
        {!m_choices.imageGroups.isEmpty(), "ImageGroupsInstallImages.Label", &Migrator::migrateImageGroups},
        {!m_choices.bootImage.isEmpty(), "BootImage.Label", &Migrator::migrateBootImage},
        {!m_choices.driverGroups.isEmpty(), "DriverGroups.Label", &Migrator::migrateDriverGroups},
        {!m_choices.driverPackages.isEmpty(), "DriverPackages.Label", &Migrator::migrateDriverPackages},
        {!m_choices.clients.isEmpty(), "PrestagedDevices.Label", &Migrator::migrateClients},
        {!m_choices.transmissions.isEmpty(), "MulticastTransmissions.Label", &Migrator::migrateTransmissions},
        {m_choices.stopWds, "WDSService.Label", &Migrator::stopWds},
    };
    stages.removeIf([](const Stage &stage) { return !stage.isWanted; });
    m_stageCount = std::max(1, int(stages.size()));
    try {
        for (m_stage = 0; m_stage < stages.size(); ++m_stage) {
            m_token.throwIfCancelled();
            const Stage stage = stages.at(m_stage);
            const QString title = loc(stage.title);
            Q_EMIT progressed(title, m_stage * 100 / m_stageCount);
            Q_EMIT logged(Level::Info, title);
            co_await attempt(title, [this, stage] { return (this->*stage.work)(); });
        }
        Q_EMIT progressed(loc("Done.Label"), 100);
    } catch (const Cancelled &) {
        m_summary.wasCancelled = true;
        Q_EMIT logged(Level::Warning, loc("MigrationStoppedWhatWasMigrated.Message"));
    }
    co_return m_summary;
}

void Migrator::done(const QString &message)
{
    ++m_summary.migrated;
    Q_EMIT logged(Level::Good, message);
}

void Migrator::skipped(const QString &message)
{
    ++m_summary.skipped;
    Q_EMIT logged(Level::Warning, message);
}

void Migrator::setPercent(qint64 percentOfStage)
{
    Q_EMIT progressed({}, int((m_stage * 100 + std::clamp<qint64>(percentOfStage, 0, 100)) / m_stageCount));
}

Task<bool> Migrator::attempt(QString what, std::function<Task<>()> work)
{
    try {
        co_await work();
        co_return true;
    } catch (const Cancelled &) {
        throw;
    } catch (const std::exception &e) {
        ++m_summary.failed;
        Q_EMIT logged(Level::Error, what + ": "_L1 + describeError(e));
    }
    co_return false;
}

Task<Json> Migrator::waitForJob(Json job, std::function<void(int)> progress, bool canCancel)
{
    int failures = 0;
    while (!isFinished(job)) {
        if (progress)
            progress(int(num(job, "progress")));
        co_await delay(1000, canCancel ? m_token : CancelToken());
        try {
            const Json latest = co_await m_api.job(str(job, "id"));
            if (!latest.isEmpty())
                job = latest;
            failures = 0;
        } catch (const ApiError &e) {
            // The job goes on when the server cannot be reached for a moment.
            if (!e.isConnectionFailure() || ++failures > 30)
                throw;
        }
    }
    co_return job;
}

Task<> Migrator::migrateSettings()
{
    const Json wds = obj(m_inventory, "settings");
    Json sds = co_await m_api.getObject(u"api/server/settings"_s);
    sds.insert(u"responsePolicy"_s, !flagOr(wds, "answerClients", true) ? u"RespondToNone"_s : flag(wds, "answerOnlyKnownClients") ? u"KnownOnly"_s : u"All"_s);
    sds.insert(u"requireApprovalForUnknown"_s, flag(wds, "requireApproval"));
    sds.insert(u"pendingPollIntervalSeconds"_s, numOr(wds, "pollIntervalSeconds", 10));
    sds.insert(u"pendingMaxRetries"_s, numOr(wds, "pollMaxRetry", 2160));
    copyText(sds, "pendingMessage", wds, "pendingMessage");
    sds.insert(u"pendingRecordRetentionDays"_s, numOr(wds, "approvedRetentionDays", 30));
    copyText(sds, "namingPolicy", wds, "namingPolicy");
    const QString unitType = str(wds, "ouType").toLower();
    if (unitType == "userdomain"_L1) {
        sds.insert(u"accountLocation"_s, u"UserDomain"_s);
    } else if (unitType == "userou"_L1) {
        sds.insert(u"accountLocation"_s, u"UserOrganizationalUnit"_s);
    } else if (unitType == "serverdomain"_L1 || str(wds, "newMachineOU").trimmed().isEmpty()) {
        sds.insert(u"accountLocation"_s, u"ServerDomain"_s);
        if (unitType == "custom"_L1)
            Q_EMIT logged(Level::Warning, loc("WDSUsesCustomComputerAccount.Message"));
    } else {
        sds.insert(u"accountLocation"_s, u"Specific"_s);
        sds.insert(u"organizationalUnit"_s, field(wds, "newMachineOU"));
    }
    sds.insert(u"joinDomain"_s, flagOr(wds, "joinDomain", true));
    copyText(sds, "defaultJoinRights", wds, "defaultJoinRights");
    copyText(sds, "defaultJoinUser", wds, "defaultJoinUser");
    sds.insert(u"clientLoggingEnabled"_s, flag(wds, "clientLoggingEnabled"));
    sds.insert(u"clientLoggingLevel"_s, Values::ClientLogLevels.at(std::clamp<qint64>(numOr(wds, "clientLogLevel", 3), 0, 3)));
    copyText(sds, "defaultBootProgram", wds, "defaultBootProgram");
    if (!str(wds, "multicastStart").trimmed().isEmpty() && !str(wds, "multicastEnd").trimmed().isEmpty()) {
        copyText(sds, "multicastAddressStart", wds, "multicastStart");
        copyText(sds, "multicastAddressEnd", wds, "multicastEnd");
    }
    if (num(wds, "udpStartPort") > 0 && num(wds, "udpEndPort") >= num(wds, "udpStartPort")) {
        sds.insert(u"multicastPortStart"_s, num(wds, "udpStartPort"));
        sds.insert(u"multicastPortEnd"_s, num(wds, "udpEndPort"));
    }
    const QString policy = str(wds, "slowClientPolicy").toLower();
    sds.insert(u"multicastTransferMode"_s, !policy.contains("multistream"_L1) ? u"SingleSession"_s : numOr(wds, "multistreamCount", 2) >= 3 ? u"ThreeStreams"_s : u"TwoStreams"_s);
    sds.insert(u"multicastSlowClientThresholdKbps"_s, policy.contains("autodisconnect"_L1) ? num(wds, "autoDisconnectKbps") : 0);
    sds.insert(u"multicastFallbackToUnicast"_s, flagOr(wds, "slowClientFallback", true));
    if (num(wds, "multicastTtl") > 0)
        sds.insert(u"multicastTimeToLive"_s, std::min<qint64>(255, num(wds, "multicastTtl")));
    co_await m_api.put(u"api/server/settings"_s, sds);
    done(loc("ServerSettingsMigratedAnswerPolicy.Message"));
    Q_EMIT logged(Level::Info, loc("WDSSettingsWithoutSDSCounterpart.Message"));
}

Task<> Migrator::migrateUnattend()
{
    const Json files = obj(m_inventory, "clientUnattend");
    // WDS has files for BIOS and for UEFI, SDS one for both; the one for BIOS comes first.
    QStringList names = files.keys();
    std::stable_partition(names.begin(), names.end(), [](const QString &name) { return !name.endsWith("uefi"_L1, Qt::CaseInsensitive); });
    QHash<QString, QString> used;
    for (const QString &name : std::as_const(names)) {
        m_token.throwIfCancelled();
        const QString architecture = sdsArchitecture(name.endsWith("uefi"_L1, Qt::CaseInsensitive) ? name.chopped(4) : name);
        if (architecture.isEmpty()) {
            skipped(loc.f("ClientUnattendSDSHasNo.Message", name));
        } else if (used.contains(architecture)) {
            skipped(loc.f("ClientUnattendSDSAlreadyGets.Message", name, used.value(architecture), architecture));
        } else {
            used.insert(architecture, name);
            const QString xml = files.value(name).toString();
            if (co_await attempt(loc.f("ClientUnattend.Label", name), [this, architecture, xml] { return m_api.setXml("api/server/client-unattend/"_L1 + architecture, xml); }))
                done(loc.f("ClientUnattendSetFile.Message", architecture, name));
        }
    }
}

Task<> Migrator::migrateImageGroups()
{
    const JsonList existing = co_await m_api.getList(u"api/image-groups"_s);
    qint64 total = 0;
    qint64 before = 0;
    for (const Choices::ImageGroup &chosen : std::as_const(m_choices.imageGroups))
        total += num(chosen.group, "bytes");
    for (const Choices::ImageGroup &chosen : std::as_const(m_choices.imageGroups)) {
        m_token.throwIfCancelled();
        const QString name = str(chosen.group, "name");
        const qint64 bytes = num(chosen.group, "bytes");
        const QString label = loc.f("ImageGroup.Label", name);
        if (std::any_of(existing.begin(), existing.end(), [&name](const Json &group) { return sameText(str(group, "name"), name); })) {
            skipped(loc.f("ImageGroupAlreadyExistsSDS.Message", name));
        } else {
            QString conflict;
            const bool good = co_await attempt(label, [&]() -> Task<> {
                QStringList files;
                for (const Json &image : chosen.images)
                    files << str(image, "fileName");
                Q_EMIT logged(Level::Info, loc.f("ServerCopyingImageGroup.Message", name, formatBytes(bytes)));
                Json job;
                try {
                    job = co_await m_api.post("api/server/wds/image-groups/"_L1 + Api::seg(name) + "/copy"_L1, Json{{u"images"_s, QJsonArray::fromStringList(files)}});
                } catch (const ApiError &e) {
                    if (e.status() != 409)
                        throw;
                    conflict = describeError(e);
                }
                if (!conflict.isEmpty())
                    co_return;
                // The copy of a group is not cut short: half a group is of no use.
                job = co_await waitForJob(job, [this, total, before, bytes](int percent) { setPercent(total > 0 ? (before + bytes * percent / 100) * 100 / total : percent); }, false);
                mustSucceed(job, "CopyJobEndedStatus.Message");
                const QStringList warnings = strs(jobResult(job).toObject(), "warnings");
                for (const QString &warning : warnings)
                    Q_EMIT logged(Level::Warning, warning);
            });
            if (!conflict.isEmpty())
                skipped(label + ": "_L1 + conflict);
            else if (good)
                co_await attempt(label, [&] { return finishImageGroup(chosen.group, chosen.images); });
        }
        before += bytes;
        setPercent(total > 0 ? before * 100 / total : 100);
    }
}

Task<> Migrator::finishImageGroup(Json group, JsonList images)
{
    const QString name = str(group, "name");
    if (has(group, "acl"))
        co_await attempt(loc.f("PermissionsImageGroup.Label", name), [&]() -> Task<> { co_await m_api.put("api/image-groups/"_L1 + Api::seg(name) + "/acl"_L1, obj(group, "acl")); });
    const JsonList registered = co_await m_api.getList(u"api/images"_s + Api::query({{"group", name}}));
    for (const Json &image : std::as_const(images)) {
        const QString label = name + u'\\' + str(image, "fileName");
        const auto found = std::find_if(registered.begin(), registered.end(), [&image](const Json &i) { return sameText(str(i, "fileName"), str(image, "fileName")); });
        co_await attempt(label, [&]() -> Task<> {
            if (found == registered.end())
                throw AppError(loc("SDSDidNotRegisterCopied.Message"));
            co_await migrateImage("api/images/"_L1 + str(*found, "id"), label, image);
        });
    }
    if (images.isEmpty()) {
        done(loc.f("ImageGroupEmpty.Message", name));
    } else if (images.size() < list(group, "images").size()) {
        // The data of the images that were left out goes.
        try {
            const Json job = co_await waitForJob(co_await m_api.post("api/image-groups/"_L1 + Api::seg(name) + "/compact"_L1), {}, false);
            Q_EMIT logged(succeeded(job) ? Level::Info : Level::Warning, loc.f("ResRWMCompacted.Message", name, describe("JobStatus", str(job, "status"))));
        } catch (const std::exception &e) {
            Q_EMIT logged(Level::Warning, loc.f("ResRWMCouldNotCompacted.Message", name, describeError(e)));
        }
    }
}

Task<> Migrator::migrateImage(QString path, QString label, Json image)
{
    Json changes{{u"name"_s, field(image, "name")}, {u"description"_s, str(image, "description")}, {u"enabled"_s, flag(image, "enabled")}};
    if (has(image, "priority") && !flag(image, "priorityDefaulted"))
        changes.insert(u"priority"_s, std::min<qint64>(std::numeric_limits<int>::max(), num(image, "priority")));
    co_await m_api.patch(path, changes);
    if (has(image, "acl"))
        co_await m_api.put(path + "/acl"_L1, obj(image, "acl"));
    QJsonArray filters;
    const JsonList wdsFilters = list(image, "filters");
    for (const Json &filter : wdsFilters) {
        const QString type = knownType(Values::ImageFilterTypes, str(filter, "type"));
        if (type.isEmpty())
            Q_EMIT logged(Level::Warning, loc.f("SDSHasNoImageFilter.Message", label, str(filter, "type")));
        else if (strs(filter, "values").isEmpty())
            Q_EMIT logged(Level::Warning, loc.f("ImageFilterHasNoValues.Message", label, str(filter, "type")));
        else
            filters << Json{{u"type"_s, type}, {u"policy"_s, field(filter, "policy")}, {u"values"_s, field(filter, "values")}};
    }
    if (!filters.isEmpty())
        co_await m_api.putArray(path + "/filters"_L1, filters);
    QStringList extras;
    if (flag(image, "hasUnattend"))
        extras << loc("UnattendFile.Label");
    if (!filters.isEmpty())
        extras << loc.f("ImageFilterS.Label", int(filters.size()));
    const QString with = extras.isEmpty() ? QString() : loc.f("With.Label", extras.size() == 2 ? loc.f("And.Label", extras.at(0), extras.at(1)) : extras.first());
    done(loc.f("InstallImage.Message", str(image, "name"), label, with));
}

Task<> Migrator::migrateBootImage()
{
    const Json boot = m_choices.bootImage;
    Q_EMIT logged(Level::Info, loc.f("ServerCopyingBootImage.Message", str(boot, "fileName"), str(boot, "architecture")));
    const Json request{{u"architecture"_s, field(boot, "architecture")}, {u"fileName"_s, field(boot, "fileName")}};
    const Json job = co_await waitForJob(co_await m_api.post(u"api/server/wds/boot-image"_s, request), [this](int percent) { setPercent(percent); }, false);
    mustSucceed(job, "CopyJobEndedStatus.Message");
    done(loc.f("BootImageNowSDSBoot.Message", str(boot, "name")));
}

Task<> Migrator::readDriverGroups()
{
    const JsonList groups = co_await m_api.getList(u"api/driver-groups"_s);
    m_driverGroups.clear();
    for (const Json &group : groups)
        m_driverGroups << str(group, "name");
}

Task<> Migrator::migrateDriverGroups()
{
    co_await readDriverGroups();
    for (const Json &group : std::as_const(m_choices.driverGroups)) {
        m_token.throwIfCancelled();
        const QString name = str(group, "name");
        if (m_driverGroups.contains(name, Qt::CaseInsensitive)) {
            skipped(loc.f("DriverGroupAlreadyExistsSDS.Message", name));
            continue;
        }
        co_await attempt(loc.f("DriverGroup.Label", name), [&]() -> Task<> {
            QJsonArray filters;
            const JsonList wdsFilters = list(group, "filters");
            for (const Json &filter : wdsFilters) {
                if (const Json translated = driverFilter(name, filter); !translated.isEmpty())
                    filters << translated;
            }
            co_await m_api.post(u"api/driver-groups"_s, Json{{u"name"_s, name}, {u"enabled"_s, flagOr(group, "enabled", true)},
                                                             {u"applicability"_s, sameText(str(group, "applicability"), u"All"_s) ? u"All"_s : u"Matching"_s}, {u"filters"_s, filters}});
            m_driverGroups << name;
            done(loc.f("DriverGroupFilterS.Message", name, int(filters.size())));
        });
    }
}

Json Migrator::driverFilter(const QString &group, const Json &filter)
{
    const QString wdsType = str(filter, "type");
    const QString type = knownType(Values::DriverFilterTypes, wdsType);
    const QString policy = str(filter, "policy");
    if (type.isEmpty()) {
        Q_EMIT logged(Level::Warning, loc.f("DriverGroupSDSHasNo.Message", group, wdsType));
        return {};
    }
    if (!Values::FilterPolicies.contains(policy)) {
        Q_EMIT logged(Level::Warning, loc.f("DriverGroupFilterUsesWDS.Message", group, wdsType, policy));
        return {};
    }
    QStringList values = strs(filter, "values");
    if (type == "InstallImage"_L1) { // WDS names images by id, SDS by name
        QHash<QString, QString> names;
        const JsonList groups = list(m_inventory, "imageGroups");
        for (const Json &imageGroup : groups) {
            const JsonList images = list(imageGroup, "images");
            for (const Json &image : images)
                names.insert(str(image, "id").toLower(), str(image, "name"));
        }
        const QStringList ids = std::exchange(values, {});
        for (const QString &id : ids) {
            const QString name = names.value(id.toLower());
            if (name.isEmpty())
                Q_EMIT logged(Level::Warning, loc.f("DriverGroupInstallImageFilter.Message", group, id));
            else if (!values.contains(name, Qt::CaseInsensitive))
                values << name;
        }
    }
    if (values.isEmpty()) {
        Q_EMIT logged(Level::Warning, loc.f("DriverGroupFilterHasNo.Message", group, wdsType));
        return {};
    }
    return {{u"type"_s, type}, {u"policy"_s, policy}, {u"values"_s, QJsonArray::fromStringList(values)}};
}

Task<> Migrator::migrateDriverPackages()
{
    if (m_driverGroups.isEmpty())
        co_await readDriverGroups();
    const JsonList existing = co_await m_api.getList(u"api/drivers"_s);
    const qsizetype count = m_choices.driverPackages.size();
    for (qsizetype i = 0; i < count; ++i) {
        m_token.throwIfCancelled();
        setPercent(i * 100 / count);
        const Json package = m_choices.driverPackages.at(i);
        co_await attempt(loc.f("DriverPackage.Label", str(package, "name")), [&] { return migrateDriverPackage(package, existing); });
    }
}

Task<> Migrator::migrateDriverPackage(Json package, JsonList existing)
{
    const QString name = str(package, "name");
    const QString architecture = sdsArchitecture(str(package, "architecture"));
    const QString path = str(package, "infPath");
    const QString inf = path.sliced(std::max(path.lastIndexOf(u'\\'), path.lastIndexOf(u'/')) + 1);
    QStringList groups = strs(package, "groups");
    groups.removeIf([this](const QString &group) { return !m_driverGroups.contains(group, Qt::CaseInsensitive); });
    for (const Json &other : std::as_const(existing)) {
        if (!sameText(str(other, "infName"), inf) || !sameText(str(other, "version"), str(package, "version")) || !sameText(str(other, "architecture"), architecture))
            continue;
        for (const QString &group : std::as_const(groups))
            co_await m_api.post("api/driver-groups/"_L1 + Api::seg(group) + "/packages"_L1, Json{{u"packageIds"_s, QJsonArray{str(other, "id")}}});
        skipped(loc.f("DriverPackageAlreadySDS.Message", name, groups.isEmpty() ? QString() : loc.f("Added.Label", groups.join(", "_L1))));
        co_return;
    }
    const Json request{{u"sourcePath"_s, path},
                       {u"architectures"_s, architecture.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(QJsonArray{architecture})},
                       {u"driverGroups"_s, QJsonArray::fromStringList(groups)},
                       {u"enabled"_s, flagOr(package, "enabled", true)}};
    const Json job = co_await waitForJob(co_await m_api.post(u"api/drivers/import"_s, request), {}, true);
    mustSucceed(job, "ImportJobEndedStatus.Message");
    done(loc.f("DriverPackage.Message", name, groups.isEmpty() ? QString() : loc.f("In.Label", groups.join(", "_L1))));
}

Task<> Migrator::migrateClients()
{
    const JsonList existing = co_await m_api.getList(u"api/computers"_s);
    for (const Json &client : std::as_const(m_choices.clients)) {
        m_token.throwIfCancelled();
        const QString name = str(client, "name").trimmed();
        const QString label = loc.f("Device.Label", name, str(client, "deviceId"));
        QString id = str(client, "deviceId");
        id.removeIf([](QChar c) { return QStringView(u"{}-: ").contains(c); });
        const QString mac = id.size() == 12 ? normalizeMac(id) : QString();
        const QUuid guid = id.size() == 32 ? QUuid::fromString(u"%1-%2-%3-%4-%5"_s.arg(id.first(8), id.sliced(8, 4), id.sliced(12, 4), id.sliced(16, 4), id.sliced(20))) : QUuid();
        if (name.isEmpty() || (mac.isEmpty() && guid.isNull())) {
            skipped(loc.f("NoNameNoMACAddress.Message", label));
            continue;
        }
        const bool isKnown = std::any_of(existing.begin(), existing.end(), [&](const Json &other) {
            return sameText(str(other, "name"), name) || (!mac.isEmpty() && normalizeMac(str(other, "macAddress")) == mac) || (!guid.isNull() && QUuid::fromString(str(other, "smbiosGuid")) == guid);
        });
        if (isKnown) {
            skipped(loc.f("AlreadyKnownComputerSDS.Message", label));
            continue;
        }
        if (!has(client, "unattendXml") && !str(client, "unattendFile").trimmed().isEmpty())
            Q_EMIT logged(Level::Warning, loc.f("ClientUnattendFileCouldNot.Message", label, str(client, "unattendFile")));
        Json request{{u"name"_s, name},
                     {u"macAddress"_s, orNull(mac)},
                     {u"smbiosGuid"_s, orNull(guid.isNull() ? QString() : guid.toString(QUuid::WithoutBraces))},
                     {u"description"_s, u"Migrated from WDS"_s},
                     {u"joinDomain"_s, flagOr(client, "joinDomain", true)},
                     {u"imageGroup"_s, orNull(str(client, "group"))},
                     {u"clientUnattend"_s, orNull(str(client, "unattendXml"))}};
        for (const char *key : {"domain", "organizationalUnit", "user", "joinRights", "referralServer", "bootProgram", "bootImagePath"})
            request.insert(QLatin1StringView(key), orNull(str(client, key)));
        co_await attempt(label, [&]() -> Task<> {
            co_await m_api.post(u"api/computers"_s, request);
            done(label + u'.');
        });
    }
}

Task<> Migrator::migrateTransmissions()
{
    const JsonList images = co_await m_api.getList(u"api/images"_s);
    for (const Json &transmission : std::as_const(m_choices.transmissions)) {
        m_token.throwIfCancelled();
        const QString label = loc.f("Transmission.Label", str(transmission, "name"));
        const QString group = str(transmission, "imageGroup");
        const QString file = str(transmission, "fileName");
        const auto image = std::find_if(images.begin(), images.end(), [&](const Json &i) { return sameText(str(i, "groupName"), group) && sameText(str(i, "fileName"), file); });
        if (image == images.end()) {
            skipped(loc.f("ImageNotSDS.Message", label, group, file));
            continue;
        }
        const QDateTime start = when(transmission, "startTime");
        const Json request{{u"name"_s, field(transmission, "name")},
                           {u"installImageId"_s, field(*image, "id")},
                           {u"type"_s, field(transmission, "type")},
                           {u"startClientThreshold"_s, has(transmission, "clientThreshold") ? field(transmission, "clientThreshold") : QJsonValue(QJsonValue::Null)},
                           {u"startTimeUtc"_s, start.isValid() ? QJsonValue(start.toUTC().toString(Qt::ISODate)) : QJsonValue(QJsonValue::Null)}};
        co_await attempt(label, [&]() -> Task<> {
            co_await m_api.post(u"api/multicast"_s, request);
            done(label + u'.');
        });
    }
}

Task<> Migrator::stopWds()
{
    co_await attempt(loc("StoppingWDSService.Label"), [this]() -> Task<> {
        const Json result = co_await m_api.slowRequest("POST", u"api/server/wds/stop"_s);
        done(loc("WDSServiceStoppedDisabledWDS.Message"));
        if (flag(result, "pxeServerRestarted"))
            done(loc("SharpPXEServiceWasRestartedCan.Message"));
        if (const QString warning = str(result, "warning"); !warning.isEmpty()) {
            ++m_summary.failed;
            Q_EMIT logged(Level::Error, loc("RestartingSharpPXEServiceRestartHand.Message") + ": "_L1 + warning);
        }
    });
}
}
