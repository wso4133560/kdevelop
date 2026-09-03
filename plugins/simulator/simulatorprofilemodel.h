/*
    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include <QString>
#include <QVector>

namespace GrepSimulator
{

struct PeRecord
{
    int pe = -1;
    int step = -1;
    QString details;
};

struct CycleRecord
{
    int machineCycle = -1;
    qint64 startClock = -1;
    qint64 endClock = -1;
    int activePeCount = 0;
    QVector<PeRecord> peRecords;
};

struct BankAccessRecord
{
    int bank = -1;
    qint64 readCount = 0;
    qint64 writeCount = 0;
};

struct MemoryRecord
{
    int bank = -1;
    int index = -1;
    qint64 logicalAddress = -1;
    QString value;
};

struct Profile
{
    QString simulatorVersion;
    QVector<CycleRecord> cycles;
    QVector<BankAccessRecord> banks;
    QVector<MemoryRecord> memory;
    qint64 totalClockCycles = 0;
    int peakActivePeCount = 0;
};

class ProfileParser
{
public:
    static bool parse(const QString& text, Profile* profile, QString* error = nullptr);
    static qint64 logicalAddress(int bank, int index);
};

}
