#pragma once

#include "page.h"

/// Creates the page of a node of the navigation tree; null for a node without one.
Page *createPage(const QString &key, PageContext &context);

/// Color of the status of a job.
QColor jobStatusColor(const Json &job);

/// Columns shared by the lists of driver packages.
QList<Column> driverColumns(const Loc &loc, bool full);
