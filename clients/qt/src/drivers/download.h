// Downloads from the public web sites of computer manufacturers.
#pragma once

#include "core/task.h"

#include <QString>

/// Downloads a file over HTTPS and checks it with the digests that are not empty. Throws AppError.
Task<> downloadPublic(QString url, QString target, QString sha256, QString md5, std::function<void(int)> progress, CancelToken token);
