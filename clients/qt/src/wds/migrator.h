// Brings the Windows Deployment Services server that runs next to the SDS server over to SDS.
#pragma once

#include "core/task.h"
#include "net/api.h"

namespace Wds
{
enum class Level { Info, Good, Warning, Error };

/// What the user has chosen to migrate; the objects are those of the inventory.
struct Choices {
    struct ImageGroup {
        Json group;
        JsonList images;
    };
    bool settings = false;
    bool unattend = false;
    bool stopWds = false;
    QList<ImageGroup> imageGroups;
    Json bootImage;
    JsonList driverGroups;
    JsonList driverPackages;
    JsonList clients;
    JsonList transmissions;
};

struct Summary {
    int migrated = 0;
    int skipped = 0;
    int failed = 0;
    bool wasCancelled = false;
};

QString describeFilters(const JsonList &filters);
/// A field that is true when the server leaves it out.
bool flagOr(const Json &object, const char *key, bool missing);

class Migrator : public QObject
{
    Q_OBJECT
public:
    Migrator(Api &api, const Json &inventory, const Choices &choices, const CancelToken &token, QObject *parent = nullptr);
    /// Never throws for the failure of an item: that is counted and logged.
    Task<Summary> run();

Q_SIGNALS:
    void logged(Wds::Level level, const QString &message);
    /// An empty stage: still the same one.
    void progressed(const QString &stage, int percent);

private:
    Task<> migrateSettings();
    Task<> migrateUnattend();
    Task<> migrateImageGroups();
    Task<> finishImageGroup(Json group, JsonList images);
    Task<> migrateImage(QString path, QString label, Json image);
    Task<> migrateBootImage();
    Task<> migrateDriverGroups();
    Task<> migrateDriverPackages();
    Task<> migrateDriverPackage(Json package, JsonList existing);
    Task<> migrateClients();
    Task<> migrateTransmissions();
    Task<> stopWds();

    Json driverFilter(const QString &group, const Json &filter);
    Task<> readDriverGroups();
    Task<Json> waitForJob(Json job, std::function<void(int)> progress, bool canCancel);
    /// Runs work; an error counts as a failure of the item. False when it failed.
    Task<bool> attempt(QString what, std::function<Task<>()> work);
    void done(const QString &message);
    void skipped(const QString &message);
    void setPercent(qint64 percentOfStage);

    Api &m_api;
    Json m_inventory;
    Choices m_choices;
    CancelToken m_token;
    Summary m_summary;
    QStringList m_driverGroups;
    int m_stage = 0;
    int m_stageCount = 1;
};
}
