/*
    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "../simulatorprofilemodel.h"

#include <QFile>
#include <QTest>

#include <utility>

class TestSimulatorProfileModel : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void parsesCyclesBanksAndFinalMemory()
    {
        const QString input = QStringLiteral(
            "Simulator version: 20150317\n"
            "Copy in shared memory\n"
            "ADDRESS : DATA\n"
            "[0-0] : 0x11\n"
            "Machine Cycle [7] starts at clock cycle 10\n"
            "PE[0] @0: add\n"
            "PE[1] @0: sub\n"
            "Machine Cycle [7] ends at clock cycle 13\n"
            "Bank[3] read count is 8\n"
            "Bank[3] write count is 2\n"
            "Data in shared memory\n"
            "ADDRESS : DATA\n"
            "[3-1] : 0x22\n");

        GrepSimulator::Profile profile;
        QString error;
        QVERIFY2(GrepSimulator::ProfileParser::parse(input, &profile, &error), qPrintable(error));
        QCOMPARE(profile.simulatorVersion, QStringLiteral("20150317"));
        QCOMPARE(profile.cycles.size(), 1);
        QCOMPARE(profile.cycles.first().machineCycle, 7);
        QCOMPARE(profile.cycles.first().startClock, 10);
        QCOMPARE(profile.cycles.first().endClock, 13);
        QCOMPARE(profile.cycles.first().activePeCount, 2);
        QCOMPARE(profile.cycles.first().peRecords.size(), 2);
        QCOMPARE(profile.cycles.first().peRecords.at(1).pe, 1);
        QCOMPARE(profile.cycles.first().peRecords.at(1).details, QStringLiteral("sub"));
        QCOMPARE(profile.totalClockCycles, 13);
        QCOMPARE(profile.peakActivePeCount, 2);
        QCOMPARE(profile.banks.size(), 1);
        QCOMPARE(profile.banks.first().readCount, 8);
        QCOMPARE(profile.banks.first().writeCount, 2);
        QCOMPARE(profile.memory.size(), 1);
        QCOMPARE(profile.memory.first().value, QStringLiteral("0x22"));
        QCOMPARE(profile.memory.first().logicalAddress, 35);
    }

    void mapsDocumentedSharedMemoryLayout()
    {
        QCOMPARE(GrepSimulator::ProfileParser::logicalAddress(0, 0), 0);
        QCOMPARE(GrepSimulator::ProfileParser::logicalAddress(3, 1), 35);
        QCOMPARE(GrepSimulator::ProfileParser::logicalAddress(31, 63), 2047);
        QCOMPARE(GrepSimulator::ProfileParser::logicalAddress(32, 0), 2048);
        QCOMPARE(GrepSimulator::ProfileParser::logicalAddress(63, 63), 4095);
        QCOMPARE(GrepSimulator::ProfileParser::logicalAddress(0, 64), -1);
    }

    void rejectsEmptyAndUnknownInput()
    {
        GrepSimulator::Profile profile;
        QString error;
        QVERIFY(!GrepSimulator::ProfileParser::parse(QString(), &profile, &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!GrepSimulator::ProfileParser::parse(QStringLiteral("not a profile"), &profile, &error));
        QVERIFY(!error.isEmpty());
    }

    void parsesExternalProfileWhenProvided()
    {
        const QString path = qEnvironmentVariable("RRISE_GREP_PROFILE_TEST_FILE");
        if (path.isEmpty()) {
            QSKIP("RRISE_GREP_PROFILE_TEST_FILE is not set");
        }

        QFile file(path);
        QVERIFY2(file.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(file.errorString()));
        GrepSimulator::Profile profile;
        QString error;
        QVERIFY2(GrepSimulator::ProfileParser::parse(QString::fromLocal8Bit(file.readAll()), &profile, &error),
                 qPrintable(error));
        QCOMPARE(profile.simulatorVersion, QStringLiteral("20150317"));
        QCOMPARE(profile.cycles.size(), 498);
        QCOMPARE(profile.banks.size(), 32);
        QCOMPARE(profile.memory.size(), 72);
        QCOMPARE(profile.totalClockCycles, 6040);

        qsizetype peRecordCount = 0;
        for (const auto& cycle : std::as_const(profile.cycles)) {
            peRecordCount += cycle.peRecords.size();
        }
        QCOMPARE(peRecordCount, 16092);
    }
};

QTEST_MAIN(TestSimulatorProfileModel)

#include "test_simulatorprofilemodel.moc"
