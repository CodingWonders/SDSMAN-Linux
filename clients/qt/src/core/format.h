// Texts for sizes, dates, durations and the values of the server.
#pragma once

#include "json.h"

#include <QPair>

using Choice = QPair<QString, QString>; // value, text
using Choices = QList<Choice>;

namespace Values
{
inline const QStringList Architectures{QStringLiteral("x86"), QStringLiteral("amd64"), QStringLiteral("arm64")};
inline const QStringList ResponsePolicies{QStringLiteral("RespondToNone"), QStringLiteral("KnownOnly"), QStringLiteral("All")};
inline const QStringList AccountLocations{QStringLiteral("ServerDomain"), QStringLiteral("UserDomain"), QStringLiteral("UserOrganizationalUnit"), QStringLiteral("Specific")};
inline const QStringList JoinRights{QStringLiteral("JoinOnly"), QStringLiteral("Full")};
inline const QStringList ClientLogLevels{QStringLiteral("None"), QStringLiteral("Errors"), QStringLiteral("Warnings"), QStringLiteral("Info")};
inline const QStringList TransferModes{QStringLiteral("SingleSession"), QStringLiteral("TwoStreams"), QStringLiteral("ThreeStreams")};
inline const QStringList MulticastTypes{QStringLiteral("AutoCast"), QStringLiteral("ScheduledCast")};
inline const QStringList PendingStatuses{QStringLiteral("Pending"), QStringLiteral("Approved"), QStringLiteral("Rejected")};
inline const QStringList AclAccess{QStringLiteral("Read"), QStringLiteral("Modify"), QStringLiteral("FullControl")};
inline const QStringList DriverApplicability{QStringLiteral("Matching"), QStringLiteral("All")};
inline const QStringList FilterPolicies{QStringLiteral("Include"), QStringLiteral("Exclude")};
inline const QStringList ImageFilterTypes{QStringLiteral("Manufacturer"), QStringLiteral("Model"), QStringLiteral("ChassisType"), QStringLiteral("BiosVendor"), QStringLiteral("BiosVersion"), QStringLiteral("Uuid")};
inline const QStringList DriverFilterTypes{QStringLiteral("Manufacturer"), QStringLiteral("Model"), QStringLiteral("ChassisType"), QStringLiteral("BiosVendor"), QStringLiteral("BiosVersion"), QStringLiteral("InstallImage"), QStringLiteral("OsVersion"), QStringLiteral("OsEdition"), QStringLiteral("OsLanguage")};
}

QString formatBytes(qint64 bytes);
QString formatDuration(qint64 seconds);
/// Short local date and time; empty for no date.
QString formatDate(const QDateTime &time);
QString formatLongDate(const QDateTime &time);

/// Localized text of a value of the server, such as describe("JobStatus", "Queued").
QString describe(const char *kind, const QString &value);
Choices describeAll(const char *kind, const QStringList &values);
/// Progress of a job with the time it took and an estimate of what is left.
QString describeJobProgress(const Json &job);
/// "Description - error" of a job.
QString describeJob(const Json &job);
QString describeDriverFilters(const JsonList &filters);

/// Values the user separated with commas or semicolons.
QStringList splitList(const QString &text);
/// Hex digits of a MAC address in upper case; empty when it is not one.
QString normalizeMac(const QString &text);
