/*
    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "simulatorprofilemodel.h"

#include <QHash>
#include <QRegularExpression>

#include <algorithm>

namespace GrepSimulator
{

qint64 ProfileParser::logicalAddress(int bank, int index)
{
    // The documented 4096-word shared memory is split into two groups of
    // 32 banks, with 64 entries in each bank.
    if (bank < 0 || bank >= 64 || index < 0 || index >= 64) {
        return -1;
    }
    return (bank >= 32 ? 2048 : 0) + static_cast<qint64>(index) * 32 + (bank % 32);
}

bool ProfileParser::parse(const QString& text, Profile* profile, QString* error)
{
    if (!profile) {
        if (error) {
            *error = QStringLiteral("结果对象为空。");
        }
        return false;
    }

    *profile = {};
    if (text.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral("ProfileResult.txt 为空。");
        }
        return false;
    }

    const QRegularExpression versionPattern(QStringLiteral(R"(^Simulator version:\s*(.+)$)"));
    const QRegularExpression cycleStartPattern(
        QStringLiteral(R"(^Machine Cycle \[(\d+)\] starts at clock cycle (\d+)$)"));
    const QRegularExpression cycleEndPattern(
        QStringLiteral(R"(^Machine Cycle \[(\d+)\] ends at clock cycle (\d+)$)"));
    const QRegularExpression pePattern(QStringLiteral(R"(^PE\[(\d+)\]\s+@(\d+):\s*(.*)$)"));
    const QRegularExpression bankReadPattern(QStringLiteral(R"(^Bank\[(\d+)\] read count is (\d+)$)"));
    const QRegularExpression bankWritePattern(QStringLiteral(R"(^Bank\[(\d+)\] write count is (\d+)$)"));
    const QRegularExpression memoryPattern(QStringLiteral(R"(^\[(\d+)-(\d+)\]\s*:\s*(\S+))"));

    QHash<int, int> cycleRows;
    QHash<int, BankAccessRecord> banks;
    int currentCycle = -1;
    bool inFinalMemorySection = false;
    bool recognized = false;

    const auto lines = text.split(QLatin1Char('\n'));
    for (QString line : lines) {
        line = line.trimmed();
        if (line.isEmpty()) {
            continue;
        }

        auto match = versionPattern.match(line);
        if (match.hasMatch()) {
            profile->simulatorVersion = match.captured(1).trimmed();
            recognized = true;
            continue;
        }

        if (line == QLatin1String("Data in shared memory")) {
            inFinalMemorySection = true;
            recognized = true;
            continue;
        }

        match = cycleStartPattern.match(line);
        if (match.hasMatch()) {
            const int cycle = match.captured(1).toInt();
            CycleRecord record;
            record.machineCycle = cycle;
            record.startClock = match.captured(2).toLongLong();
            cycleRows.insert(cycle, profile->cycles.size());
            profile->cycles.push_back(record);
            currentCycle = cycle;
            recognized = true;
            continue;
        }

        match = cycleEndPattern.match(line);
        if (match.hasMatch()) {
            const int cycle = match.captured(1).toInt();
            const auto row = cycleRows.constFind(cycle);
            if (row != cycleRows.constEnd()) {
                auto& record = profile->cycles[*row];
                record.endClock = match.captured(2).toLongLong();
                profile->totalClockCycles = std::max(profile->totalClockCycles, record.endClock);
            }
            currentCycle = -1;
            recognized = true;
            continue;
        }

        match = pePattern.match(line);
        if (currentCycle >= 0 && match.hasMatch()) {
            const auto row = cycleRows.constFind(currentCycle);
            if (row != cycleRows.constEnd()) {
                auto& record = profile->cycles[*row];
                PeRecord pe;
                pe.pe = match.captured(1).toInt();
                pe.step = match.captured(2).toInt();
                pe.details = match.captured(3).trimmed();
                record.peRecords.push_back(pe);
                record.activePeCount = record.peRecords.size();
                profile->peakActivePeCount = std::max(profile->peakActivePeCount, record.activePeCount);
            }
            continue;
        }

        match = bankReadPattern.match(line);
        if (match.hasMatch()) {
            const int bank = match.captured(1).toInt();
            auto& record = banks[bank];
            record.bank = bank;
            record.readCount = match.captured(2).toLongLong();
            recognized = true;
            continue;
        }

        match = bankWritePattern.match(line);
        if (match.hasMatch()) {
            const int bank = match.captured(1).toInt();
            auto& record = banks[bank];
            record.bank = bank;
            record.writeCount = match.captured(2).toLongLong();
            recognized = true;
            continue;
        }

        if (inFinalMemorySection) {
            match = memoryPattern.match(line);
            if (match.hasMatch()) {
                MemoryRecord record;
                record.bank = match.captured(1).toInt();
                record.index = match.captured(2).toInt();
                record.logicalAddress = logicalAddress(record.bank, record.index);
                record.value = match.captured(3);
                profile->memory.push_back(record);
                recognized = true;
            }
        }
    }

    auto bankKeys = banks.keys();
    std::sort(bankKeys.begin(), bankKeys.end());
    profile->banks.reserve(bankKeys.size());
    for (const int bank : std::as_const(bankKeys)) {
        profile->banks.push_back(banks.value(bank));
    }

    if (!recognized) {
        if (error) {
            *error = QStringLiteral("文件中没有可识别的模拟器结果。");
        }
        return false;
    }
    if (error) {
        error->clear();
    }
    return true;
}

}
