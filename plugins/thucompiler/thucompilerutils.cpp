/*
    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "thucompilerutils.h"

#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QSaveFile>

namespace ThuCompiler
{
QString compilerProblem(const QString& path)
{
    if (path.isEmpty()) {
        return QStringLiteral("未设置编译器目录");
    }
    const QDir root(path);
    QFile script(root.filePath(QStringLiteral("compile.bat")));
    if (!script.open(QIODevice::ReadOnly | QIODevice::Text) || script.size() == 0) {
        return QStringLiteral("无法读取 compile.bat");
    }
    // Older standalone releases point to the machine that built the archive.
    static const QRegularExpression fixedRoot(
        QStringLiteral(R"re(^\s*@?set\s+"?compiler_path\s*=\s*([a-z]:[\\/][^"\r\n]*|\\\\[^"\r\n]+))re"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::MultilineOption);
    const QString contents = QString::fromLocal8Bit(script.readAll());
    const auto match = fixedRoot.match(contents);
    if (match.hasMatch() && QDir(match.captured(1).trimmed()) != root) {
        return QStringLiteral("compile.bat 中的 compiler_path 指向其他目录：%1").arg(match.captured(1));
    }
    const QStringList required = {QStringLiteral("middle/runopt.bat"), QStringLiteral("backend/THUmain.exe"),
                                  QStringLiteral("backend/FFTmain.exe"), QStringLiteral("tex-convertor/GReP-Simulator.exe"),
                                  QStringLiteral("llvm/bin/clang++.exe"), QStringLiteral("llvm/bin/opt.exe")};
    for (const auto& name : required) {
        if (!QFileInfo(root.filePath(name)).isFile()) {
            return QStringLiteral("缺少 %1").arg(name);
        }
    }
    return {};
}

QString findCompiler(const QStringList& candidates)
{
    for (const auto& candidate : candidates) {
        if (candidate.trimmed().isEmpty()) {
            continue;
        }
        const auto path = QDir::cleanPath(QDir::fromNativeSeparators(candidate.trimmed()));
        if (compilerProblem(path).isEmpty()) {
            return QDir(path).absolutePath();
        }
    }
    return {};
}

// Only consider files from the empty directory created for this invocation.
QString validateFft(const QDir& work, const QString& transform, int points)
{
    const auto prefix = QStringLiteral("log.%1-").arg(transform);
    const auto schedules = work.entryList({QStringLiteral("log*.tex")}, QDir::Files | QDir::NoSymLinks);
    const QRegularExpression part(QStringLiteral(R"(^(row|col)_(\d+)(?:_opt)?$)"));
    int rows = 0;
    int columns = 0;
    for (const auto& name : schedules) {
        const QString stem = QFileInfo(name).completeBaseName();
        if (!stem.startsWith(prefix)) {
            return QStringLiteral("生成的调度文件与编译模式不符：%1").arg(name);
        }
        const auto suffix = stem.mid(prefix.size());
        const auto match = part.match(suffix);
        if (match.hasMatch()) {
            auto& dimension = match.captured(1) == QLatin1String("row") ? rows : columns;
            dimension = match.captured(2).toInt();
            if (dimension <= 0 || schedules.size() != 2) {
                return QStringLiteral("二维变换缺少有效的行或列调度：%1").arg(name);
            }
        } else if (schedules.size() != 1 || (suffix != QString::number(points) && suffix != QString::number(points) + QLatin1String("_opt"))) {
            return QStringLiteral("生成的调度文件与编译点数不符：%1").arg(name);
        }
        const QFileInfo header(work.filePath(stem + QStringLiteral(".h")));
        if (QFileInfo(work.filePath(name)).size() == 0 || !header.isFile() || header.isSymLink() || header.size() == 0) {
            return QStringLiteral("未生成完整的调度文件和配置头文件：%1 / %2").arg(name, header.fileName());
        }
    }
    if (schedules.isEmpty() || (schedules.size() == 2 && qint64(rows) * columns != points)) {
        return QStringLiteral("未生成完整的 %1 %2 点编译结果。").arg(transform).arg(points);
    }
    return {};
}

QString publishFft(const QDir& work, const QDir& output)
{
    const auto files = work.entryList({QStringLiteral("log*.tex"), QStringLiteral("log*.h"), QStringLiteral("log*.csv"),
                                       QStringLiteral("log*_tex_convertor.log")}, QDir::Files | QDir::NoSymLinks);
    for (const auto& name : files) {
        QFile source(work.filePath(name));
        QSaveFile target(output.filePath(name));
        if (!source.open(QIODevice::ReadOnly) || !target.open(QIODevice::WriteOnly)
            || target.write(source.readAll()) != source.size() || !target.commit()) {
            return QStringLiteral("无法写入编译结果：%1").arg(QDir::toNativeSeparators(target.fileName()));
        }
    }
    return {};
}
}
