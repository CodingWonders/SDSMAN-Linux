// The dialogs and wizards of the pages. Each function shows one and returns what came of it.
#pragma once

#include "net/api.h"

#include <QWidget>

/// What became of a dialog that does the same to several items.
enum class BatchResult { Cancelled, Partly, Done };

// Images
bool editImageGroup(QWidget *parent, Api &api, const Json &group); ///< an empty group creates one
BatchResult deleteImageGroups(QWidget *parent, Api &api, const JsonList &groups);
bool showImageProperties(QWidget *parent, Api &api, const Json &image, bool isAdmin);
Json exportImage(QWidget *parent, Api &api, const Json &image); ///< the job, or an empty object
JsonList copyImages(QWidget *parent, Api &api, const JsonList &images, bool move, const QStringList &targets, const QString &target);
Json replaceImage(QWidget *parent, Api &api, const Json &image);
/// False when nothing was done. The job may still be running.
bool addImagesWizard(QWidget *parent, Api &api, const QString &group, const QString &localFile, Json *job);
/// Permissions behind a path that ends with "/acl".
bool editAcl(QWidget *parent, Api &api, const QString &title, const QString &path, const Json &acl);
/// Edits one filter of an image; false when cancelled. An empty filter is a new one.
bool editImageFilter(QWidget *parent, bool canEdit, Json *filter);

// Drivers
bool showDriverProperties(QWidget *parent, Api &api, const Json &package, bool isAdmin);
bool addDriversToGroup(QWidget *parent, Api &api, const JsonList &packages, const QStringList &groups);
bool createDriverGroup(QWidget *parent, Api &api);
/// `newName` is the name after a possible change.
bool showDriverGroupProperties(QWidget *parent, Api &api, const Json &group, bool isAdmin, QString *newName);
/// `packages`: every package of the groups, once.
BatchResult deleteDriverGroups(QWidget *parent, Api &api, const QString &question, const JsonList &groups, const JsonList &packages);
bool addPackagesToGroup(QWidget *parent, Api &api, const QString &group, const JsonList &packages);
bool addDriversWizard(QWidget *parent, Api &api, const QString &localFile, Json *job, bool *groupCreated);
bool addDriverPackWizard(QWidget *parent, Api &api, const QString &localFile, JsonList *jobs, bool *groupsCreated);

// Clients
bool addComputerWizard(QWidget *parent, Api &api);
bool showComputerProperties(QWidget *parent, Api &api, const Json &computer, bool isAdmin, bool unattend);
BatchResult deleteComputers(QWidget *parent, Api &api, const JsonList &computers);
void showPendingDevice(QWidget *parent, const Json &device);
/// All pending devices when the list is empty.
BatchResult approveDevices(QWidget *parent, Api &api, const JsonList &devices, bool all, QString *message);
BatchResult rejectDevices(QWidget *parent, Api &api, const JsonList &devices);

// Others
bool createTransmission(QWidget *parent, Api &api, const JsonList &images);
void showJobs(QWidget *parent, Api &api, const JsonList &jobs);
bool migrateFromWds(QWidget *parent, Api &api, const QString &serverHost, bool isAdmin);
void showAbout(QWidget *parent);
