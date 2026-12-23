/*
    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "thucompilerutils.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

class TestThuCompiler : public QObject
{
    Q_OBJECT

    static void put(const QDir& dir, const QString& name, const QByteArray& data = QByteArrayLiteral("generated"))
    {
        QFile file(dir.filePath(name));
        QVERIFY(dir.mkpath(QFileInfo(file).absolutePath()));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(data), data.size());
    }

private Q_SLOTS:
    void compilerSelection()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QDir custom(temp.filePath(QStringLiteral("custom compiler")));
        const QDir bundled(temp.filePath(QStringLiteral("bundled")));
        for (const auto& dir : {custom, bundled}) {
            put(dir, QStringLiteral("compile.bat"), QByteArrayLiteral("set \"compiler_path=%~dp0.\"\r\n"));
            for (auto name : {"backend/THUmain.exe", "backend/FFTmain.exe", "middle/runopt.bat",
                              "tex-convertor/GReP-Simulator.exe", "llvm/bin/clang++.exe", "llvm/bin/opt.exe"}) {
                put(dir, QString::fromLatin1(name));
            }
        }
        const QStringList roots = {QString(), temp.filePath(QStringLiteral("missing")), custom.path(), bundled.path()};
        QCOMPARE(ThuCompiler::findCompiler(roots), custom.path());
        put(custom, QStringLiteral("compile.bat"), QByteArrayLiteral("@echo off\r\nset \"compiler_path=D:\\old\\release\"\r\n"));
        QCOMPARE(ThuCompiler::findCompiler(roots), bundled.path());
        put(custom, QStringLiteral("compile.bat"), QByteArrayLiteral("set \"compiler_path=%~dp0\"\r\n"));
        QVERIFY(QFile::remove(custom.filePath(QStringLiteral("backend/FFTmain.exe"))));
        QCOMPARE(ThuCompiler::findCompiler(roots), bundled.path());
        QVERIFY(QFile::remove(bundled.filePath(QStringLiteral("compile.bat"))));
        QVERIFY(ThuCompiler::findCompiler(roots).isEmpty());
    }

    void freshOutputs()
    {
        QTemporaryDir output;
        QVERIFY(output.isValid());
        const QDir dest(output.path());
        const auto fft = QStringLiteral("FFT");
        const auto tex = QStringLiteral("log.FFT-1024_opt.tex");
        const auto header = QStringLiteral("log.FFT-1024_opt.h");
        put(dest, tex);
        put(dest, header, QByteArrayLiteral("old"));
        QTemporaryDir temp(dest.filePath(QStringLiteral("run-XXXXXX")));
        QVERIFY(temp.isValid());
        const QDir work(temp.path());
        QVERIFY(!ThuCompiler::validateFft(work, fft, 1024).isEmpty());
        put(work, tex);
        QVERIFY(!ThuCompiler::validateFft(work, fft, 1024).isEmpty());
        put(work, header, QByteArray());
        QVERIFY(!ThuCompiler::validateFft(work, fft, 1024).isEmpty());
        put(work, header);
        QVERIFY(!ThuCompiler::validateFft(work, QStringLiteral("IFFT"), 1024).isEmpty());
        QVERIFY(!ThuCompiler::validateFft(work, fft, 32768).isEmpty());
        QVERIFY(ThuCompiler::validateFft(work, fft, 1024).isEmpty());
        QCOMPARE(QFileInfo(dest.filePath(header)).size(), 3);
        QVERIFY(ThuCompiler::publishFft(work, dest).isEmpty());
        QFile result(dest.filePath(header));
        QVERIFY(result.open(QIODevice::ReadOnly));
        QCOMPARE(result.readAll(), QByteArrayLiteral("generated"));
    }

    void twoDimensional()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QDir work(temp.path());
        const auto ifft = QStringLiteral("IFFT");
        put(work, QStringLiteral("log.IFFT-row_1024.tex"));
        put(work, QStringLiteral("log.IFFT-row_1024.h"));
        QVERIFY(!ThuCompiler::validateFft(work, ifft, 32768).isEmpty());
        put(work, QStringLiteral("log.IFFT-col_32.tex"));
        QVERIFY(!ThuCompiler::validateFft(work, ifft, 32768).isEmpty());
        put(work, QStringLiteral("log.IFFT-col_32.h"));
        QVERIFY(!ThuCompiler::validateFft(work, ifft, 8192).isEmpty());
        QVERIFY(ThuCompiler::validateFft(work, ifft, 32768).isEmpty());
    }

    void rejectInvalidDimension()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QDir work(temp.path());
        put(work, QStringLiteral("log.FFT-row_0.tex"));
        put(work, QStringLiteral("log.FFT-row_0.h"));
        QVERIFY(!ThuCompiler::validateFft(work, QStringLiteral("FFT"), 1024).isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestThuCompiler)
#include "test_thucompiler.moc"
