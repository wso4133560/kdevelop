/*
    SPDX-FileCopyrightText: 2009 Andreas Pakulat <apaku@gmx.de>

    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "commandexecutor.h"

#include "processlinemaker.h"

#include <KProcess>
#include <KShell>

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <string>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace KDevelop {

class CommandExecutorPrivate
{
public:
    explicit CommandExecutorPrivate(CommandExecutor* cmd)
        : m_exec(cmd)
        , m_useShell(false)
    {
    }

    ~CommandExecutorPrivate()
    {
        cleanupWin7FilePolling();
    }

    CommandExecutor* m_exec;
    KProcess* m_process;
    ProcessLineMaker* m_lineMaker;
    QString m_command;
    QStringList m_args;
    QString m_workDir;
    QMap<QString, QString> m_env;
    bool m_useShell;

    // Qt's Win7 compatibility build can lose overlapped-pipe notifications.
    // Start a native child with a shareable output file and poll its handle so
    // output and completion remain available without changing normal builds.
    bool m_win7FilePolling = false;
    bool m_win7Finished = false;
    QTimer* m_win7PollTimer = nullptr;
    QString m_win7OutputPath;
    qint64 m_win7OutputOffset = 0;
#ifdef Q_OS_WIN
    HANDLE m_win7ProcessHandle = nullptr;
    HANDLE m_win7OutputReadHandle = INVALID_HANDLE_VALUE;
    HANDLE m_win7OutputWriteHandle = INVALID_HANDLE_VALUE;
#endif

    bool shouldUseWin7FilePolling() const
    {
#ifdef Q_OS_WIN
        return qEnvironmentVariableIntValue("RRISE_WIN7_SAFE_MODE") > 0;
#else
        return false;
#endif
    }

    bool prepareWin7FilePolling()
    {
        // Keep the regular Qt process path everywhere else. The file-backed
        // fallback is enabled only by the Win7 launcher because that platform
        // can lose overlapped-pipe notifications during long builds.
        if (!shouldUseWin7FilePolling()) {
            return false;
        }

        m_win7FilePolling = true;
        m_win7Finished = false;
        m_win7OutputOffset = 0;

        const auto configuredTemp = QStandardPaths::writableLocation(QStandardPaths::TempLocation);
        const auto tempDir = configuredTemp.isEmpty() ? QDir::tempPath() : configuredTemp;
        const auto token = QStringLiteral("%1-%2")
            .arg(QCoreApplication::applicationPid())
            .arg(reinterpret_cast<quintptr>(this), 0, 16);
        m_win7OutputPath = QDir(tempDir).filePath(QStringLiteral("rrise-command-%1.log").arg(token));
        QFile::remove(m_win7OutputPath);

        m_win7PollTimer = new QTimer(m_exec);
        m_win7PollTimer->setInterval(100);
        QObject::connect(m_win7PollTimer, &QTimer::timeout, m_exec, [this] {
            pollWin7FileProcess();
        });
        return true;
    }

    void startWin7FilePolling()
    {
        if (m_win7FilePolling && m_win7PollTimer) {
            m_win7PollTimer->start();
        }
    }

    void drainWin7Output(bool flush)
    {
#ifdef Q_OS_WIN
        // stdout and stderr share one file. Reading from the last offset
        // preserves stream order and lets ProcessLineMaker receive the same
        // incremental data as it would from normal process pipes.
        if (m_win7OutputReadHandle != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER size;
            if (GetFileSizeEx(m_win7OutputReadHandle, &size) && size.QuadPart > m_win7OutputOffset) {
                while (m_win7OutputOffset < size.QuadPart) {
                    LARGE_INTEGER offset;
                    offset.QuadPart = m_win7OutputOffset;
                    if (!SetFilePointerEx(m_win7OutputReadHandle, offset, nullptr, FILE_BEGIN)) {
                        break;
                    }

                    const auto remaining = size.QuadPart - m_win7OutputOffset;
                    const auto chunkSize = static_cast<DWORD>(qMin<qint64>(remaining, 64 * 1024));
                    QByteArray data(static_cast<int>(chunkSize), '\0');
                    DWORD bytesRead = 0;
                    if (!ReadFile(m_win7OutputReadHandle, data.data(), chunkSize, &bytesRead, nullptr)
                        || bytesRead == 0) {
                        break;
                    }

                    data.truncate(static_cast<int>(bytesRead));
                    m_win7OutputOffset += bytesRead;
                    m_lineMaker->slotReceivedStdout(data);
                }
            }
        }
#endif

        if (flush) {
            m_lineMaker->flushBuffers();
        }
    }

    void cleanupWin7FilePolling()
    {
        if (m_win7PollTimer) {
            m_win7PollTimer->stop();
            m_win7PollTimer->deleteLater();
            m_win7PollTimer = nullptr;
        }
#ifdef Q_OS_WIN
        if (m_win7ProcessHandle) {
            CloseHandle(m_win7ProcessHandle);
            m_win7ProcessHandle = nullptr;
        }
        if (m_win7OutputReadHandle != INVALID_HANDLE_VALUE) {
            CloseHandle(m_win7OutputReadHandle);
            m_win7OutputReadHandle = INVALID_HANDLE_VALUE;
        }
        if (m_win7OutputWriteHandle != INVALID_HANDLE_VALUE) {
            CloseHandle(m_win7OutputWriteHandle);
            m_win7OutputWriteHandle = INVALID_HANDLE_VALUE;
        }
#endif
        if (!m_win7OutputPath.isEmpty()) {
            QFile::remove(m_win7OutputPath);
            m_win7OutputPath.clear();
        }
        m_win7FilePolling = false;
    }

#ifdef Q_OS_WIN
    static QString quoteWindowsArgument(const QString& argument)
    {
        if (argument.isEmpty()) {
            return QStringLiteral("\"\"");
        }

        bool needsQuotes = false;
        for (const QChar character : argument) {
            if (character.isSpace() || character == QLatin1Char('"')) {
                needsQuotes = true;
                break;
            }
        }
        if (!needsQuotes) {
            return argument;
        }

        QString result;
        result.reserve(argument.size() + 2);
        result += QLatin1Char('"');
        int backslashes = 0;
        for (const QChar character : argument) {
            if (character == QLatin1Char('\\')) {
                ++backslashes;
            } else if (character == QLatin1Char('"')) {
                result += QString(backslashes * 2 + 1, QLatin1Char('\\'));
                result += character;
                backslashes = 0;
            } else {
                result += QString(backslashes, QLatin1Char('\\'));
                result += character;
                backslashes = 0;
            }
        }
        result += QString(backslashes * 2, QLatin1Char('\\'));
        result += QLatin1Char('"');
        return result;
    }

    QString nativeProgram() const
    {
        if (m_useShell) {
            return qEnvironmentVariable("COMSPEC", QStringLiteral("cmd.exe"));
        }
        return m_command;
    }

    QString nativeApplicationName() const
    {
        const auto program = nativeProgram();
        const QFileInfo programInfo(program);
        if (programInfo.isAbsolute()) {
            return programInfo.absoluteFilePath();
        }

        if (!m_workDir.isEmpty()) {
            const auto localProgram = QDir(m_workDir).absoluteFilePath(program);
            if (QFileInfo::exists(localProgram)) {
                return localProgram;
            }
        }

        const auto resolvedProgram = QStandardPaths::findExecutable(program);
        return resolvedProgram.isEmpty() ? program : resolvedProgram;
    }

    QString nativeCommandLine() const
    {
        const auto program = nativeProgram();
        QStringList arguments = m_args;
        if (m_useShell) {
            QStringList quotedArguments;
            quotedArguments.reserve(arguments.size());
            for (const QString& argument : std::as_const(arguments)) {
                quotedArguments << KShell::quoteArg(argument);
            }
            arguments = {QStringLiteral("/d"), QStringLiteral("/s"), QStringLiteral("/c"),
                         m_command + QLatin1Char(' ') + quotedArguments.join(QLatin1Char(' '))};
        }

        // cmd.exe requires a separate application name when launched through
        // CreateProcessW. Its command line itself must keep a conventional
        // argv[0], rather than the fully qualified executable path.
        QString result = quoteWindowsArgument(QFileInfo(program).fileName());
        for (const QString& argument : std::as_const(arguments)) {
            result += QLatin1Char(' ');
            result += quoteWindowsArgument(argument);
        }
        return result;
    }

    std::wstring nativeEnvironment() const
    {
        auto environment = QProcessEnvironment::systemEnvironment();
        for (auto it = m_env.constBegin(), itEnd = m_env.constEnd(); it != itEnd; ++it) {
            environment.insert(it.key(), it.value());
        }

        std::wstring result;
        for (const QString& entry : environment.toStringList()) {
            result += entry.toStdWString();
            result += L'\0';
        }
        result += L'\0';
        return result;
    }

    bool startWin7FileProcess()
    {
        // CreateProcessW is used so the child inherits explicit standard
        // handles. Only the write handle is inherited; the read handle stays
        // private to RRISE for polling.
        SECURITY_ATTRIBUTES inheritableAttributes = {sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        SECURITY_ATTRIBUTES nonInheritableAttributes = {sizeof(SECURITY_ATTRIBUTES), nullptr, FALSE};
        const auto outputPath = m_win7OutputPath.toStdWString();

        m_win7OutputWriteHandle = CreateFileW(outputPath.c_str(),
                                               GENERIC_WRITE,
                                               FILE_SHARE_READ | FILE_SHARE_WRITE,
                                               &inheritableAttributes,
                                               CREATE_ALWAYS,
                                               FILE_ATTRIBUTE_NORMAL,
                                               nullptr);
        if (m_win7OutputWriteHandle == INVALID_HANDLE_VALUE) {
            cleanupWin7FilePolling();
            emit m_exec->failed(QProcess::FailedToStart);
            return false;
        }

        m_win7OutputReadHandle = CreateFileW(outputPath.c_str(),
                                              GENERIC_READ,
                                              FILE_SHARE_READ | FILE_SHARE_WRITE,
                                              &nonInheritableAttributes,
                                              OPEN_EXISTING,
                                              FILE_ATTRIBUTE_NORMAL,
                                              nullptr);
        HANDLE inputHandle = CreateFileW(L"NUL",
                                         GENERIC_READ,
                                         FILE_SHARE_READ | FILE_SHARE_WRITE,
                                         &inheritableAttributes,
                                         OPEN_EXISTING,
                                         FILE_ATTRIBUTE_NORMAL,
                                         nullptr);
        if (m_win7OutputReadHandle == INVALID_HANDLE_VALUE || inputHandle == INVALID_HANDLE_VALUE) {
            if (inputHandle != INVALID_HANDLE_VALUE) {
                CloseHandle(inputHandle);
            }
            cleanupWin7FilePolling();
            emit m_exec->failed(QProcess::FailedToStart);
            return false;
        }

        STARTUPINFOW startupInfo = {sizeof(STARTUPINFOW)};
        startupInfo.dwFlags = STARTF_USESTDHANDLES;
        startupInfo.hStdInput = inputHandle;
        startupInfo.hStdOutput = m_win7OutputWriteHandle;
        startupInfo.hStdError = m_win7OutputWriteHandle;

        PROCESS_INFORMATION processInfo = {};
        auto command = nativeCommandLine().toStdWString();
        const auto applicationName = nativeApplicationName().toStdWString();
        auto environment = nativeEnvironment();
        const auto workingDirectory = m_workDir.toStdWString();
        const BOOL started = CreateProcessW(applicationName.c_str(),
                                            command.data(),
                                            nullptr,
                                            nullptr,
                                            TRUE,
                                            CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                                            environment.data(),
                                            workingDirectory.empty() ? nullptr : workingDirectory.c_str(),
                                            &startupInfo,
                                            &processInfo);
        CloseHandle(inputHandle);
        CloseHandle(m_win7OutputWriteHandle);
        m_win7OutputWriteHandle = INVALID_HANDLE_VALUE;

        if (!started) {
            cleanupWin7FilePolling();
            emit m_exec->failed(QProcess::FailedToStart);
            return false;
        }

        CloseHandle(processInfo.hThread);
        m_win7ProcessHandle = processInfo.hProcess;
        return true;
    }
#endif

    void finishWin7FileProcess(int code)
    {
        if (!m_win7FilePolling || m_win7Finished) {
            return;
        }

        m_win7Finished = true;
        if (m_win7PollTimer) {
            m_win7PollTimer->stop();
        }
        drainWin7Output(true);
        cleanupWin7FilePolling();
        emit m_exec->completed(code);
    }

    void pollWin7FileProcess()
    {
        if (!m_win7FilePolling || m_win7Finished) {
            return;
        }

        // Drain before checking completion so the final partial line is not
        // lost when the child exits between timer ticks.
        drainWin7Output(false);

#ifdef Q_OS_WIN
        if (m_win7ProcessHandle && WaitForSingleObject(m_win7ProcessHandle, 0) == WAIT_OBJECT_0) {
            DWORD exitCode = 1;
            if (!GetExitCodeProcess(m_win7ProcessHandle, &exitCode)) {
                exitCode = 1;
            }
            finishWin7FileProcess(static_cast<int>(exitCode));
            return;
        }
#endif
    }

    void procError(QProcess::ProcessError error)
    {
#ifdef Q_OS_WIN
        if (m_win7FilePolling || m_win7Finished) {
            return;
        }
#endif
        Q_UNUSED(error)
        m_lineMaker->flushBuffers();
        emit m_exec->failed(error);
    }
    void procFinished(int code, QProcess::ExitStatus status)
    {
#ifdef Q_OS_WIN
        if (m_win7FilePolling || m_win7Finished) {
            if (m_win7Finished) {
                return;
            }
            Q_UNUSED(status)
            finishWin7FileProcess(code);
            return;
        }
#endif
        m_lineMaker->flushBuffers();
        if (status == QProcess::NormalExit)
            emit m_exec->completed(code);
    }
};

CommandExecutor::CommandExecutor(const QString& command, QObject* parent)
    : QObject(parent)
    , d_ptr(new CommandExecutorPrivate(this))
{
    Q_D(CommandExecutor);

    d->m_process = new KProcess(this);
    d->m_process->setOutputChannelMode(KProcess::SeparateChannels);
    d->m_lineMaker = new ProcessLineMaker(d->m_process);
    d->m_command = command;
    connect(d->m_lineMaker, &ProcessLineMaker::receivedStdoutLines,
            this, &CommandExecutor::receivedStandardOutput);
    connect(d->m_lineMaker, &ProcessLineMaker::receivedStderrLines,
            this, &CommandExecutor::receivedStandardError);
    connect(d->m_process, &QProcess::errorOccurred,
            this, [this](QProcess::ProcessError error) {
            Q_D(CommandExecutor);
            d->procError(error);
        });
    connect(d->m_process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus status) {
            Q_D(CommandExecutor);
            d->procFinished(code, status);
        });
}

CommandExecutor::~CommandExecutor()
{
    Q_D(CommandExecutor);

    d->cleanupWin7FilePolling();
    delete d->m_process;
    delete d->m_lineMaker;
}

void CommandExecutor::setEnvironment(const QMap<QString, QString>& env)
{
    Q_D(CommandExecutor);

    d->m_env = env;
}

void CommandExecutor::setEnvironment(const QStringList& env)
{
    Q_D(CommandExecutor);

    QMap<QString, QString> envmap;
    for (const QString& var : env) {
        int sep = var.indexOf(QLatin1Char('='));
        envmap.insert(var.left(sep), var.mid(sep + 1));
    }

    d->m_env = envmap;
}

void CommandExecutor::setArguments(const QStringList& args)
{
    Q_D(CommandExecutor);

    d->m_args = args;
}

void CommandExecutor::setWorkingDirectory(const QString& dir)
{
    Q_D(CommandExecutor);

    d->m_workDir = dir;
}

bool CommandExecutor::useShell() const
{
    Q_D(const CommandExecutor);

    return d->m_useShell;
}

void CommandExecutor::setUseShell(bool shell)
{
    Q_D(CommandExecutor);

    d->m_useShell = shell;
}

void CommandExecutor::start()
{
    Q_D(CommandExecutor);

    for (auto it = d->m_env.constBegin(), itEnd = d->m_env.constEnd(); it != itEnd; ++it) {
        d->m_process->setEnv(it.key(), it.value());
    }

    if (d->prepareWin7FilePolling()) {
#ifdef Q_OS_WIN
        // This path owns process lifetime and emits the same signals as
        // KProcess. Returning here prevents a second process from starting
        // through the normal Qt path.
        if (d->startWin7FileProcess()) {
            d->startWin7FilePolling();
        }
        return;
#endif
    }

    d->m_process->setWorkingDirectory(d->m_workDir);
    if (!d->m_useShell) {
        d->m_process->setProgram(d->m_command, d->m_args);
    } else {
        QStringList arguments;
        arguments.reserve(d->m_args.size());
        for (const QString& a : std::as_const(d->m_args)) {
            arguments << KShell::quoteArg(a);
        }

        d->m_process->setShellCommand(d->m_command + QLatin1Char(' ') + arguments.join(QLatin1Char(' ')));
    }

    d->m_process->start();
}

void CommandExecutor::setCommand(const QString& command)
{
    Q_D(CommandExecutor);

    d->m_command = command;
}

void CommandExecutor::kill()
{
    Q_D(CommandExecutor);

#ifdef Q_OS_WIN
    if (d->m_win7ProcessHandle) {
        TerminateProcess(d->m_win7ProcessHandle, 1);
    }
#endif
    d->m_process->kill();
}

QString CommandExecutor::command() const
{
    Q_D(const CommandExecutor);

    return d->m_command;
}

QStringList CommandExecutor::arguments() const
{
    Q_D(const CommandExecutor);

    return d->m_args;
}

QString CommandExecutor::workingDirectory() const
{
    Q_D(const CommandExecutor);

    return d->m_workDir;
}

}

#include "moc_commandexecutor.cpp"
