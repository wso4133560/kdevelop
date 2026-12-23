/*
    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include <QStringList>

class QDir;

namespace ThuCompiler
{
QString compilerProblem(const QString& path);
QString findCompiler(const QStringList& candidates);
QString validateFft(const QDir& work, const QString& transform, int points);
QString publishFft(const QDir& work, const QDir& output);
}
