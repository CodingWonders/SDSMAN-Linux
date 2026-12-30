// What the server did with imported drivers, for the wizards that add some.
#pragma once

#include "core/json.h"

/// The lists of the results of import jobs.
struct ImportResult {
    JsonList imported;
    JsonList duplicates;
    JsonList skipped;

    void add(const Json &job);
    bool isEmpty() const { return imported.isEmpty() && duplicates.isEmpty(); }
    /// All of it as text; empty when there is nothing.
    QString details(bool onlyFileNames) const;
};
