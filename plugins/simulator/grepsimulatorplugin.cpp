/*
    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "simulatorprofilemodel.h"

#include <interfaces/icore.h>
#include <interfaces/iplugin.h>
#include <interfaces/iproject.h>
#include <interfaces/iprojectcontroller.h>
#include <interfaces/iuicontroller.h>
#include <util/path.h>

#include <KActionCollection>
#include <KConfigGroup>
#include <KLocalizedString>
#include <KPluginFactory>
#include <KSharedConfig>

#include <QAction>
#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSplitter>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextCursor>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace
{

enum class DataMode
{
    Decimal,
    Hexadecimal,
    Binary,
};

enum FileFieldId
{
    ScheduleFile,
    InitialMemoryFile,
    ViewedMemoryFile,
    InitialRegisterFile,
    SoftwareConfigFile,
    ProfileFile,
    FileFieldCount,
};

struct FileField
{
    QString settingsKey;
    QString defaultName;
    QString filter;
    bool required = false;
    bool output = false;
    QLineEdit* edit = nullptr;
    QLabel* status = nullptr;
};

QString quotedArgument(const QString& argument)
{
    if (!argument.contains(QLatin1Char(' ')) && !argument.contains(QLatin1Char('\t'))) {
        return argument;
    }
    QString result = argument;
    result.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QLatin1Char('"') + result + QLatin1Char('"');
}

class GrepSimulatorView : public QWidget
{
    Q_OBJECT

public:
    explicit GrepSimulatorView(QWidget* parent = nullptr)
        : QWidget(parent)
        , m_workingDirectoryEdit(new QLineEdit(this))
        , m_executableEdit(new QLineEdit(this))
        , m_modeCombo(new QComboBox(this))
        , m_runButton(new QPushButton(QIcon::fromTheme(QStringLiteral("media-playback-start")),
                                     QStringLiteral("运行模拟"), this))
        , m_stopButton(new QPushButton(QIcon::fromTheme(QStringLiteral("media-playback-stop")),
                                      QStringLiteral("停止"), this))
        , m_validateButton(new QPushButton(QIcon::fromTheme(QStringLiteral("dialog-ok-apply")),
                                          QStringLiteral("检查输入"), this))
        , m_syntaxButton(new QPushButton(QIcon::fromTheme(QStringLiteral("tools-check-spelling")),
                                        QStringLiteral("检查调度"), this))
        , m_loadResultButton(new QPushButton(QIcon::fromTheme(QStringLiteral("document-open")),
                                            QStringLiteral("加载结果"), this))
        , m_openDirectoryButton(new QPushButton(QIcon::fromTheme(QStringLiteral("folder-open")),
                                               QStringLiteral("打开目录"), this))
        , m_statusLabel(new QLabel(this))
        , m_summaryLabel(new QLabel(this))
        , m_cycleTable(createTable({QStringLiteral("机器周期"), QStringLiteral("开始时钟"),
                                    QStringLiteral("结束时钟"), QStringLiteral("耗时"),
                                    QStringLiteral("活跃 PE")}))
        , m_peTable(createTable({QStringLiteral("PE"), QStringLiteral("步骤"), QStringLiteral("执行详情")}))
        , m_bankTable(createTable({QStringLiteral("Bank"), QStringLiteral("读取"),
                                   QStringLiteral("写入"), QStringLiteral("合计")}))
        , m_memoryTable(createTable({QStringLiteral("Bank-索引"), QStringLiteral("逻辑地址"),
                                     QStringLiteral("十六进制地址"), QStringLiteral("值")}))
        , m_rawResult(new QPlainTextEdit(this))
        , m_console(new QPlainTextEdit(this))
        , m_process(new QProcess(this))
    {
        buildUi();
        readSettings();
        updateAllFileStatus();

        connect(m_runButton, &QPushButton::clicked, this, [this]() { startSimulator(false); });
        connect(m_stopButton, &QPushButton::clicked, this, &GrepSimulatorView::stopSimulator);
        connect(m_validateButton, &QPushButton::clicked, this, &GrepSimulatorView::validateInputs);
        connect(m_syntaxButton, &QPushButton::clicked, this, [this]() { startSimulator(true); });
        connect(m_loadResultButton, &QPushButton::clicked, this, &GrepSimulatorView::chooseAndLoadResult);
        connect(m_openDirectoryButton, &QPushButton::clicked, this, &GrepSimulatorView::openWorkingDirectory);
        connect(m_cycleTable, &QTableWidget::itemSelectionChanged, this, &GrepSimulatorView::updatePeTable);
        connect(m_process, &QProcess::readyReadStandardOutput, this, &GrepSimulatorView::readProcessOutput);
        connect(m_process, &QProcess::errorOccurred, this, &GrepSimulatorView::processError);
        connect(m_process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
                this, &GrepSimulatorView::processFinished);
    }

    ~GrepSimulatorView() override
    {
        writeSettings();
        if (m_process->state() != QProcess::NotRunning) {
            m_process->kill();
            m_process->waitForFinished(1000);
        }
    }

private:
    static QTableWidget* createTable(const QStringList& headers)
    {
        auto* table = new QTableWidget;
        table->setColumnCount(headers.size());
        table->setHorizontalHeaderLabels(headers);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->setAlternatingRowColors(true);
        table->verticalHeader()->setVisible(false);
        table->horizontalHeader()->setStretchLastSection(true);
        return table;
    }

    void buildUi()
    {
        setObjectName(QStringLiteral("grepSimulatorView"));

        m_modeCombo->addItem(QStringLiteral("十进制"), static_cast<int>(DataMode::Decimal));
        m_modeCombo->addItem(QStringLiteral("十六进制"), static_cast<int>(DataMode::Hexadecimal));
        m_modeCombo->addItem(QStringLiteral("二进制"), static_cast<int>(DataMode::Binary));
        m_stopButton->setEnabled(false);
        m_statusLabel->setText(QStringLiteral("就绪"));
        m_statusLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_summaryLabel->setText(QStringLiteral("尚未加载模拟结果"));
        m_summaryLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_rawResult->setReadOnly(true);
        m_rawResult->setLineWrapMode(QPlainTextEdit::NoWrap);
        m_console->setReadOnly(true);
        m_console->setLineWrapMode(QPlainTextEdit::NoWrap);
        m_console->setMaximumBlockCount(20000);

        auto* actions = new QHBoxLayout;
        actions->addWidget(m_runButton);
        actions->addWidget(m_stopButton);
        actions->addWidget(m_validateButton);
        actions->addWidget(m_syntaxButton);
        actions->addSpacing(12);
        actions->addWidget(m_loadResultButton);
        actions->addWidget(m_openDirectoryButton);
        actions->addStretch();
        actions->addWidget(new QLabel(QStringLiteral("数据格式："), this));
        actions->addWidget(m_modeCombo);

        auto* settingsWidget = new QWidget(this);
        auto* settingsLayout = new QGridLayout(settingsWidget);
        settingsLayout->setColumnStretch(1, 1);
        int row = 0;
        addDirectoryRow(settingsLayout, row++);
        addExecutableRow(settingsLayout, row++);
        addFileRow(settingsLayout, row++, QStringLiteral("调度文件"), QStringLiteral("ScheduleFile"),
                   QStringLiteral("Schedule.tex"), QStringLiteral("LaTeX 文件 (*.tex);;所有文件 (*)"), true, false);
        addFileRow(settingsLayout, row++, QStringLiteral("共享内存初始化"), QStringLiteral("InitialMemoryFile"),
                   QStringLiteral("InitMemoryMap.txt"), QStringLiteral("文本文件 (*.txt);;所有文件 (*)"), true, false);
        addFileRow(settingsLayout, row++, QStringLiteral("共享内存观察"), QStringLiteral("ViewedMemoryFile"),
                   QStringLiteral("ViewMemoryMap.txt"), QStringLiteral("文本文件 (*.txt);;所有文件 (*)"), false, false);
        addFileRow(settingsLayout, row++, QStringLiteral("全局寄存器初始化"), QStringLiteral("InitialRegisterFile"),
                   QStringLiteral("InitGlobalReg.txt"), QStringLiteral("文本文件 (*.txt);;所有文件 (*)"), false, false);
        addFileRow(settingsLayout, row++, QStringLiteral("软件配置输出"), QStringLiteral("SoftwareConfigFile"),
                   QStringLiteral("ConfigPack_sw.txt"), QStringLiteral("文本文件 (*.txt);;所有文件 (*)"), false, true);
        addFileRow(settingsLayout, row++, QStringLiteral("模拟结果输出"), QStringLiteral("ProfileFile"),
                   QStringLiteral("ProfileResult.txt"), QStringLiteral("文本文件 (*.txt);;所有文件 (*)"), false, true);
        Q_ASSERT(m_fileFields.size() == FileFieldCount);

        auto* cyclePage = new QWidget(this);
        auto* cycleLayout = new QVBoxLayout(cyclePage);
        cycleLayout->setContentsMargins(0, 0, 0, 0);
        auto* cycleSplitter = new QSplitter(Qt::Vertical, cyclePage);
        cycleSplitter->addWidget(m_cycleTable);
        cycleSplitter->addWidget(m_peTable);
        cycleSplitter->setStretchFactor(0, 2);
        cycleSplitter->setStretchFactor(1, 1);
        cycleLayout->addWidget(cycleSplitter);

        auto* tabs = new QTabWidget(this);
        tabs->addTab(cyclePage, QStringLiteral("周期与 PE"));
        tabs->addTab(m_bankTable, QStringLiteral("Bank 访问"));
        tabs->addTab(m_memoryTable, QStringLiteral("共享内存"));
        tabs->addTab(m_rawResult, QStringLiteral("原始结果"));
        tabs->addTab(m_console, QStringLiteral("运行日志"));

        auto* splitter = new QSplitter(Qt::Vertical, this);
        splitter->addWidget(settingsWidget);
        splitter->addWidget(tabs);
        splitter->setStretchFactor(0, 0);
        splitter->setStretchFactor(1, 1);
        splitter->setSizes({270, 430});

        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(8, 8, 8, 8);
        root->addLayout(actions);
        root->addWidget(m_statusLabel);
        root->addWidget(m_summaryLabel);
        root->addWidget(splitter, 1);
    }

    void addDirectoryRow(QGridLayout* layout, int row)
    {
        auto* chooseButton = toolButton(QStringLiteral("folder-open"), QStringLiteral("选择工作目录"));
        connect(chooseButton, &QToolButton::clicked, this, &GrepSimulatorView::chooseWorkingDirectory);
        connect(m_workingDirectoryEdit, &QLineEdit::textChanged, this, &GrepSimulatorView::updateAllFileStatus);
        layout->addWidget(new QLabel(QStringLiteral("工作目录"), this), row, 0);
        layout->addWidget(m_workingDirectoryEdit, row, 1);
        layout->addWidget(chooseButton, row, 2);
    }

    void addExecutableRow(QGridLayout* layout, int row)
    {
        auto* chooseButton = toolButton(QStringLiteral("document-open"), QStringLiteral("选择模拟器程序"));
        connect(chooseButton, &QToolButton::clicked, this, &GrepSimulatorView::chooseExecutable);
        connect(m_executableEdit, &QLineEdit::textChanged, this, &GrepSimulatorView::updateExecutableStatus);
        m_executableStatus = new QLabel(this);
        layout->addWidget(new QLabel(QStringLiteral("模拟器程序"), this), row, 0);
        layout->addWidget(m_executableEdit, row, 1);
        layout->addWidget(chooseButton, row, 2);
        layout->addWidget(m_executableStatus, row, 3);
    }

    void addFileRow(QGridLayout* layout, int row, const QString& label, const QString& settingsKey,
                    const QString& defaultName, const QString& filter, bool required, bool output)
    {
        FileField field;
        field.settingsKey = settingsKey;
        field.defaultName = defaultName;
        field.filter = filter;
        field.required = required;
        field.output = output;
        field.edit = new QLineEdit(this);
        field.status = new QLabel(this);
        const int fieldIndex = m_fileFields.size();
        m_fileFields.push_back(field);

        auto* chooseButton = toolButton(output ? QStringLiteral("document-save-as") : QStringLiteral("document-open"),
                                        output ? QStringLiteral("选择输出文件") : QStringLiteral("选择输入文件"));
        auto* openButton = toolButton(QStringLiteral("document-open-folder"), QStringLiteral("打开文件"));
        connect(chooseButton, &QToolButton::clicked, this, [this, fieldIndex]() { chooseFile(fieldIndex); });
        connect(openButton, &QToolButton::clicked, this, [this, fieldIndex]() { openFile(fieldIndex); });
        connect(field.edit, &QLineEdit::textChanged, this, [this, fieldIndex, openButton]() {
            updateFileStatus(fieldIndex);
            openButton->setEnabled(QFileInfo::exists(resolvedFilePath(fieldIndex)));
        });
        openButton->setEnabled(false);

        auto* buttons = new QHBoxLayout;
        buttons->setContentsMargins(0, 0, 0, 0);
        buttons->setSpacing(2);
        buttons->addWidget(chooseButton);
        buttons->addWidget(openButton);

        auto* buttonsWidget = new QWidget(this);
        buttonsWidget->setLayout(buttons);
        layout->addWidget(new QLabel(label + (required ? QStringLiteral(" *") : QString()), this), row, 0);
        layout->addWidget(field.edit, row, 1);
        layout->addWidget(buttonsWidget, row, 2);
        layout->addWidget(field.status, row, 3);
    }

    QToolButton* toolButton(const QString& iconName, const QString& tooltip)
    {
        auto* button = new QToolButton(this);
        button->setIcon(QIcon::fromTheme(iconName));
        button->setToolTip(tooltip);
        button->setAutoRaise(true);
        return button;
    }

    QString defaultWorkingDirectory() const
    {
        const auto projects = KDevelop::ICore::self()->projectController()->projects();
        if (!projects.isEmpty()) {
            return projects.constLast()->path().toLocalFile();
        }
        return QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    }

    QString defaultExecutable() const
    {
        const QString appDir = QCoreApplication::applicationDirPath();
        const QString environmentRoot = qEnvironmentVariable("RRISE_THU_COMPILER_ROOT");
        const QStringList candidates = {
            QDir(appDir).absoluteFilePath(QStringLiteral("../thu-compiler/tex-convertor/GReP-Simulator.exe")),
            QDir(appDir).absoluteFilePath(QStringLiteral("thu-compiler/tex-convertor/GReP-Simulator.exe")),
            environmentRoot.isEmpty()
                ? QString()
                : QDir(environmentRoot).absoluteFilePath(QStringLiteral("tex-convertor/GReP-Simulator.exe")),
        };
        for (const QString& candidate : candidates) {
            if (!candidate.isEmpty() && QFileInfo::exists(candidate)) {
                return QDir::cleanPath(candidate);
            }
        }
        return QDir::cleanPath(candidates.constFirst());
    }

    void readSettings()
    {
        KConfigGroup config(KSharedConfig::openConfig(), QStringLiteral("GrepSimulator"));
        m_workingDirectoryEdit->setText(config.readEntry(QStringLiteral("WorkingDirectory"), defaultWorkingDirectory()));
        m_executableEdit->setText(config.readEntry(QStringLiteral("Executable"), defaultExecutable()));
        m_modeCombo->setCurrentIndex(config.readEntry(QStringLiteral("DataMode"), 0));
        for (int i = 0; i < m_fileFields.size(); ++i) {
            auto& field = m_fileFields[i];
            QString fallback = field.defaultName;
            if (!field.required && !field.output
                && !QFileInfo(QDir(workingDirectory()).absoluteFilePath(field.defaultName)).isFile()) {
                fallback.clear();
            }
            field.edit->setText(config.readEntry(field.settingsKey, fallback));
        }
    }

    void writeSettings()
    {
        KConfigGroup config(KSharedConfig::openConfig(), QStringLiteral("GrepSimulator"));
        config.writeEntry(QStringLiteral("WorkingDirectory"), m_workingDirectoryEdit->text().trimmed());
        config.writeEntry(QStringLiteral("Executable"), m_executableEdit->text().trimmed());
        config.writeEntry(QStringLiteral("DataMode"), m_modeCombo->currentIndex());
        for (const auto& field : std::as_const(m_fileFields)) {
            config.writeEntry(field.settingsKey, field.edit->text().trimmed());
        }
        config.sync();
    }

    QString workingDirectory() const
    {
        return QDir::cleanPath(m_workingDirectoryEdit->text().trimmed());
    }

    QString resolvedFilePath(int fieldIndex) const
    {
        const QString text = m_fileFields.at(fieldIndex).edit->text().trimmed();
        if (text.isEmpty()) {
            return {};
        }
        if (QDir::isAbsolutePath(text)) {
            return QDir::cleanPath(text);
        }
        return QDir(workingDirectory()).absoluteFilePath(text);
    }

    QString portablePath(const QString& path) const
    {
        const QDir base(workingDirectory());
        const QString relative = base.relativeFilePath(path);
        if (!relative.startsWith(QStringLiteral("../")) && relative != QLatin1String("..")
            && !QDir::isAbsolutePath(relative)) {
            return QDir::cleanPath(relative);
        }
        return QDir::cleanPath(path);
    }

    void chooseWorkingDirectory()
    {
        const QString path = QFileDialog::getExistingDirectory(this, QStringLiteral("选择模拟器工作目录"),
                                                               workingDirectory());
        if (!path.isEmpty()) {
            m_workingDirectoryEdit->setText(QDir::cleanPath(path));
            for (const int fieldIndex : {ViewedMemoryFile, InitialRegisterFile}) {
                auto& field = m_fileFields[fieldIndex];
                if (field.edit->text().trimmed().isEmpty() || field.edit->text().trimmed() == field.defaultName) {
                    const QString conventionalPath = QDir(path).absoluteFilePath(field.defaultName);
                    field.edit->setText(QFileInfo::exists(conventionalPath) ? field.defaultName : QString());
                }
            }
        }
    }

    void chooseExecutable()
    {
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("选择 GReP-Simulator.exe"),
                                                          m_executableEdit->text().trimmed(),
                                                          QStringLiteral("程序 (*.exe);;所有文件 (*)"));
        if (!path.isEmpty()) {
            m_executableEdit->setText(QDir::cleanPath(path));
        }
    }

    void chooseFile(int fieldIndex)
    {
        auto& field = m_fileFields[fieldIndex];
        const QString current = resolvedFilePath(fieldIndex);
        const QString start = current.isEmpty() ? workingDirectory() : current;
        const QString path = field.output
            ? QFileDialog::getSaveFileName(this, QStringLiteral("选择输出文件"), start, field.filter)
            : QFileDialog::getOpenFileName(this, QStringLiteral("选择输入文件"), start, field.filter);
        if (!path.isEmpty()) {
            field.edit->setText(portablePath(path));
        }
    }

    void openFile(int fieldIndex)
    {
        const QString path = resolvedFilePath(fieldIndex);
        if (QFileInfo::exists(path)) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        }
    }

    void openWorkingDirectory()
    {
        if (QFileInfo::exists(workingDirectory())) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(workingDirectory()));
        }
    }

    void updateExecutableStatus()
    {
        m_executableStatus->setText(QFileInfo::exists(m_executableEdit->text().trimmed())
                                        ? QStringLiteral("已找到")
                                        : QStringLiteral("未找到"));
    }

    void updateAllFileStatus()
    {
        updateExecutableStatus();
        for (int i = 0; i < m_fileFields.size(); ++i) {
            updateFileStatus(i);
        }
    }

    void updateFileStatus(int fieldIndex)
    {
        const auto& field = m_fileFields.at(fieldIndex);
        const QString path = resolvedFilePath(fieldIndex);
        if (field.output) {
            field.status->setText(QFileInfo::exists(path) ? QStringLiteral("已生成") : QStringLiteral("待生成"));
        } else if (path.isEmpty() && !field.required) {
            field.status->setText(QStringLiteral("未使用"));
        } else {
            field.status->setText(QFileInfo::exists(path) ? QStringLiteral("已找到") : QStringLiteral("未找到"));
        }
    }

    DataMode dataMode() const
    {
        return static_cast<DataMode>(m_modeCombo->currentData().toInt());
    }

    bool validateMappedFile(int fieldIndex, QString* error) const
    {
        QFile file(resolvedFilePath(fieldIndex));
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            *error = QStringLiteral("无法读取 %1：%2").arg(m_fileFields[fieldIndex].defaultName, file.errorString());
            return false;
        }

        const QStringList lines = QString::fromLocal8Bit(file.readAll()).split(QLatin1Char('\n'));
        const QRegularExpression addressPattern(QStringLiteral(R"(^@(?:0[xX])?[0-9A-Fa-f]+$)"));
        const QRegularExpression decimalPattern(QStringLiteral(R"(^[-+]?\d+$)"));
        const QRegularExpression hexadecimalPattern(QStringLiteral(R"(^(?:0[xX])?[0-9A-Fa-f]+$)"));
        const QRegularExpression binaryPattern(QStringLiteral(R"(^(?:0[bB])?[01]+$)"));
        bool hasAddress = false;
        int valueCount = 0;

        for (int i = 0; i < lines.size(); ++i) {
            QString line = lines.at(i);
            const int comment = line.indexOf(QStringLiteral("//"));
            if (comment >= 0) {
                line.truncate(comment);
            }
            line = line.trimmed();
            if (line.isEmpty()) {
                continue;
            }

            if (fieldIndex == InitialRegisterFile) {
                if (!decimalPattern.match(line).hasMatch()) {
                    *error = QStringLiteral("InitGlobalReg.txt 第 %1 行不是十进制整数。").arg(i + 1);
                    return false;
                }
                ++valueCount;
                continue;
            }

            if (line.startsWith(QLatin1Char('@'))) {
                if (!addressPattern.match(line).hasMatch()) {
                    *error = QStringLiteral("%1 第 %2 行地址格式错误。").arg(m_fileFields[fieldIndex].defaultName).arg(i + 1);
                    return false;
                }
                hasAddress = true;
                continue;
            }

            if (fieldIndex == ViewedMemoryFile) {
                *error = QStringLiteral("ViewMemoryMap.txt 第 %1 行必须是 @十六进制地址。").arg(i + 1);
                return false;
            }
            if (!hasAddress) {
                *error = QStringLiteral("InitMemoryMap.txt 第 %1 行数据之前缺少 @地址。").arg(i + 1);
                return false;
            }

            const QRegularExpression* valuePattern = &decimalPattern;
            if (dataMode() == DataMode::Hexadecimal) {
                valuePattern = &hexadecimalPattern;
            } else if (dataMode() == DataMode::Binary) {
                valuePattern = &binaryPattern;
            }
            if (!valuePattern->match(line).hasMatch()) {
                *error = QStringLiteral("InitMemoryMap.txt 第 %1 行与当前数据格式不匹配。").arg(i + 1);
                return false;
            }
            ++valueCount;
        }

        if (fieldIndex == InitialRegisterFile && valueCount > 15) {
            *error = QStringLiteral("InitGlobalReg.txt 最多允许 15 个寄存器初值。");
            return false;
        }
        if (fieldIndex == InitialMemoryFile && (!hasAddress || valueCount == 0)) {
            *error = QStringLiteral("InitMemoryMap.txt 没有可加载的地址和数据。");
            return false;
        }
        if (fieldIndex == ViewedMemoryFile && !hasAddress) {
            *error = QStringLiteral("ViewMemoryMap.txt 没有观察地址。");
            return false;
        }
        return true;
    }

    bool preflight(bool syntaxOnly, QString* error, bool createOutputDirectories = false) const
    {
        const QString executable = QDir::cleanPath(m_executableEdit->text().trimmed());
        if (!QFileInfo(executable).isFile()) {
            *error = QStringLiteral("未找到 GReP-Simulator.exe。\n%1").arg(executable);
            return false;
        }
        const QDir executableDirectory = QFileInfo(executable).absoluteDir();
        QStringList missingRuntimeFiles;
        for (const QString& runtimeFile : {QStringLiteral("libstdc++-6.dll"),
                                           QStringLiteral("libgcc_s_seh-1.dll"),
                                           QStringLiteral("libwinpthread-1.dll")}) {
            if (!QFileInfo::exists(executableDirectory.absoluteFilePath(runtimeFile))) {
                missingRuntimeFiles << runtimeFile;
            }
        }
        if (!missingRuntimeFiles.isEmpty()) {
            *error = QStringLiteral("模拟器目录缺少匹配的 MinGW 运行库：%1\n%2")
                         .arg(missingRuntimeFiles.join(QStringLiteral("、")), executableDirectory.absolutePath());
            return false;
        }
        if (!QFileInfo(workingDirectory()).isDir()) {
            *error = QStringLiteral("工作目录不存在。\n%1").arg(workingDirectory());
            return false;
        }
        if (!QFileInfo(resolvedFilePath(ScheduleFile)).isFile()) {
            *error = QStringLiteral("未找到调度文件 Schedule.tex。");
            return false;
        }
        if (QFileInfo(resolvedFilePath(ScheduleFile)).size() == 0) {
            *error = QStringLiteral("调度文件 Schedule.tex 为空。");
            return false;
        }
        const QList<int> requiredOutputs = syntaxOnly
            ? QList<int>{SoftwareConfigFile}
            : QList<int>{SoftwareConfigFile, ProfileFile};
        for (const int fieldIndex : requiredOutputs) {
            const QFileInfo output(resolvedFilePath(fieldIndex));
            if (output.filePath().isEmpty()) {
                *error = QStringLiteral("未设置输出文件 %1。").arg(m_fileFields[fieldIndex].defaultName);
                return false;
            }
            if (createOutputDirectories && !QDir().mkpath(output.absolutePath())) {
                *error = QStringLiteral("无法创建输出目录。\n%1").arg(output.absolutePath());
                return false;
            }
        }
        if (syntaxOnly) {
            return true;
        }

        if (!QFileInfo(resolvedFilePath(InitialMemoryFile)).isFile()) {
            *error = QStringLiteral("未找到共享内存初始化文件 InitMemoryMap.txt。");
            return false;
        }
        if (!validateMappedFile(InitialMemoryFile, error)) {
            return false;
        }
        for (const int fieldIndex : {ViewedMemoryFile, InitialRegisterFile}) {
            const QString configured = m_fileFields[fieldIndex].edit->text().trimmed();
            if (configured.isEmpty()) {
                continue;
            }
            if (!QFileInfo(resolvedFilePath(fieldIndex)).isFile()) {
                *error = QStringLiteral("未找到可选输入文件 %1。").arg(m_fileFields[fieldIndex].defaultName);
                return false;
            }
            if (!validateMappedFile(fieldIndex, error)) {
                return false;
            }
        }
        return true;
    }

    void validateInputs()
    {
        QString error;
        if (!preflight(false, &error)) {
            m_statusLabel->setText(QStringLiteral("输入检查失败：%1").arg(error));
            QMessageBox::warning(this, QStringLiteral("输入检查失败"), error);
            return;
        }
        m_statusLabel->setText(QStringLiteral("输入文件检查通过"));
        QMessageBox::information(this, QStringLiteral("输入检查"), QStringLiteral("模拟器输入文件检查通过。"));
    }

    QStringList simulatorArguments(bool syntaxOnly) const
    {
        QStringList arguments;
        arguments << QStringLiteral("--config_tex=%1").arg(resolvedFilePath(ScheduleFile));
        arguments << QStringLiteral("--config_sw=%1").arg(resolvedFilePath(SoftwareConfigFile));
        if (syntaxOnly) {
            arguments << QStringLiteral("--no_run");
            return arguments;
        }

        arguments << QStringLiteral("--init_sm=%1").arg(resolvedFilePath(InitialMemoryFile));
        if (!m_fileFields[ViewedMemoryFile].edit->text().trimmed().isEmpty()) {
            arguments << QStringLiteral("--view_sm=%1").arg(resolvedFilePath(ViewedMemoryFile));
        }
        if (!m_fileFields[InitialRegisterFile].edit->text().trimmed().isEmpty()) {
            arguments << QStringLiteral("--init_gr=%1").arg(resolvedFilePath(InitialRegisterFile));
        }
        arguments << QStringLiteral("--profile=%1").arg(resolvedFilePath(ProfileFile));
        if (dataMode() == DataMode::Hexadecimal) {
            arguments << QStringLiteral("--hex");
        } else if (dataMode() == DataMode::Binary) {
            arguments << QStringLiteral("--binary");
        }
        return arguments;
    }

    void startSimulator(bool syntaxOnly)
    {
        if (m_process->state() != QProcess::NotRunning) {
            return;
        }

        QString error;
        if (!preflight(syntaxOnly, &error, true)) {
            m_statusLabel->setText(QStringLiteral("无法启动：%1").arg(error));
            QMessageBox::warning(this, QStringLiteral("无法启动模拟器"), error);
            return;
        }

        m_syntaxOnly = syntaxOnly;
        m_stopRequested = false;
        m_console->clear();
        if (!syntaxOnly) {
            QFile::remove(resolvedFilePath(ProfileFile));
        }
        const QString executable = QDir::cleanPath(m_executableEdit->text().trimmed());
        const QStringList arguments = simulatorArguments(syntaxOnly);
        QStringList displayedArguments;
        displayedArguments.reserve(arguments.size());
        for (const QString& argument : arguments) {
            displayedArguments << quotedArgument(argument);
        }
        appendConsole(QStringLiteral("[INFO] 模拟器：%1\n").arg(QDir::toNativeSeparators(executable)));
        appendConsole(QStringLiteral("[INFO] 工作目录：%1\n").arg(QDir::toNativeSeparators(workingDirectory())));
        appendConsole(QStringLiteral("[INFO] 命令：%1 %2\n\n")
                          .arg(quotedArgument(QDir::toNativeSeparators(executable)), displayedArguments.join(QLatin1Char(' '))));

        m_process->setProgram(executable);
        m_process->setArguments(arguments);
        m_process->setWorkingDirectory(workingDirectory());
        m_process->setProcessChannelMode(QProcess::MergedChannels);
        m_elapsed.start();
        setRunning(true);
        m_statusLabel->setText(syntaxOnly ? QStringLiteral("正在检查调度文件...") : QStringLiteral("正在运行模拟器..."));
        m_process->start();
    }

    void stopSimulator()
    {
        if (m_process->state() == QProcess::NotRunning) {
            return;
        }
        m_stopRequested = true;
        m_statusLabel->setText(QStringLiteral("正在停止模拟器..."));
        m_process->terminate();
        if (!m_process->waitForFinished(1200)) {
            m_process->kill();
        }
    }

    void readProcessOutput()
    {
        appendConsole(QString::fromLocal8Bit(m_process->readAllStandardOutput()));
    }

    void processError(QProcess::ProcessError error)
    {
        if (error != QProcess::FailedToStart) {
            return;
        }
        setRunning(false);
        const QString message = QStringLiteral("无法启动 GReP-Simulator.exe：%1").arg(m_process->errorString());
        m_statusLabel->setText(message);
        appendConsole(QStringLiteral("\n[ERROR] %1\n").arg(message));
        QMessageBox::critical(this, QStringLiteral("模拟器启动失败"), message);
    }

    void processFinished(int exitCode, QProcess::ExitStatus exitStatus)
    {
        readProcessOutput();
        setRunning(false);
        const double seconds = m_elapsed.isValid() ? m_elapsed.elapsed() / 1000.0 : 0.0;
        if (m_stopRequested) {
            m_statusLabel->setText(QStringLiteral("模拟已停止，耗时 %1 秒").arg(seconds, 0, 'f', 3));
            appendConsole(QStringLiteral("\n[INFO] 模拟已停止。\n"));
            return;
        }
        if (exitStatus != QProcess::NormalExit || exitCode != 0) {
            m_statusLabel->setText(QStringLiteral("模拟器执行失败，退出码 %1，耗时 %2 秒")
                                       .arg(exitCode).arg(seconds, 0, 'f', 3));
            appendConsole(QStringLiteral("\n[ERROR] 模拟器执行失败，退出码：%1\n").arg(exitCode));
            return;
        }
        if (m_syntaxOnly) {
            m_statusLabel->setText(QStringLiteral("调度文件检查通过，耗时 %1 秒").arg(seconds, 0, 'f', 3));
            appendConsole(QStringLiteral("\n[OK] 调度文件检查通过。\n"));
            updateAllFileStatus();
            return;
        }

        const QString profilePath = resolvedFilePath(ProfileFile);
        if (!QFileInfo::exists(profilePath)) {
            m_statusLabel->setText(QStringLiteral("模拟器已结束，但没有生成 ProfileResult.txt"));
            appendConsole(QStringLiteral("\n[ERROR] 未生成模拟结果：%1\n").arg(profilePath));
            return;
        }
        if (loadProfile(profilePath)) {
            m_statusLabel->setText(QStringLiteral("模拟完成，耗时 %1 秒").arg(seconds, 0, 'f', 3));
            appendConsole(QStringLiteral("\n[OK] 模拟完成，结果已加载。\n"));
        }
        updateAllFileStatus();
    }

    void setRunning(bool running)
    {
        m_runButton->setEnabled(!running);
        m_validateButton->setEnabled(!running);
        m_syntaxButton->setEnabled(!running);
        m_loadResultButton->setEnabled(!running);
        m_stopButton->setEnabled(running);
        m_workingDirectoryEdit->setEnabled(!running);
        m_executableEdit->setEnabled(!running);
        m_modeCombo->setEnabled(!running);
        for (const auto& field : std::as_const(m_fileFields)) {
            field.edit->setEnabled(!running);
        }
    }

    void appendConsole(const QString& text)
    {
        m_console->moveCursor(QTextCursor::End);
        m_console->insertPlainText(text);
        m_console->moveCursor(QTextCursor::End);
    }

    void chooseAndLoadResult()
    {
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("加载 ProfileResult.txt"),
                                                          resolvedFilePath(ProfileFile),
                                                          QStringLiteral("模拟结果 (*.txt);;所有文件 (*)"));
        if (path.isEmpty()) {
            return;
        }
        m_fileFields[ProfileFile].edit->setText(portablePath(path));
        if (loadProfile(path)) {
            m_statusLabel->setText(QStringLiteral("已加载模拟结果：%1").arg(QDir::toNativeSeparators(path)));
        }
    }

    bool loadProfile(const QString& path)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            const QString message = QStringLiteral("无法读取模拟结果：%1").arg(file.errorString());
            m_statusLabel->setText(message);
            QMessageBox::warning(this, QStringLiteral("加载结果失败"), message);
            return false;
        }
        const QString text = QString::fromLocal8Bit(file.readAll());
        GrepSimulator::Profile profile;
        QString error;
        if (!GrepSimulator::ProfileParser::parse(text, &profile, &error)) {
            m_statusLabel->setText(QStringLiteral("无法解析模拟结果：%1").arg(error));
            QMessageBox::warning(this, QStringLiteral("解析结果失败"), error);
            return false;
        }
        m_profile = std::move(profile);
        m_rawResult->setPlainText(text);
        populateResultTables();
        return true;
    }

    void populateResultTables()
    {
        m_cycleTable->setRowCount(m_profile.cycles.size());
        for (int row = 0; row < m_profile.cycles.size(); ++row) {
            const auto& cycle = m_profile.cycles.at(row);
            setTableNumber(m_cycleTable, row, 0, cycle.machineCycle);
            setTableNumber(m_cycleTable, row, 1, cycle.startClock);
            setTableNumber(m_cycleTable, row, 2, cycle.endClock);
            setTableNumber(m_cycleTable, row, 3,
                           cycle.startClock >= 0 && cycle.endClock >= 0 ? cycle.endClock - cycle.startClock : -1);
            setTableNumber(m_cycleTable, row, 4, cycle.activePeCount);
        }
        m_cycleTable->resizeColumnsToContents();
        m_cycleTable->horizontalHeader()->setStretchLastSection(true);

        m_bankTable->setRowCount(m_profile.banks.size());
        for (int row = 0; row < m_profile.banks.size(); ++row) {
            const auto& bank = m_profile.banks.at(row);
            setTableNumber(m_bankTable, row, 0, bank.bank);
            setTableNumber(m_bankTable, row, 1, bank.readCount);
            setTableNumber(m_bankTable, row, 2, bank.writeCount);
            setTableNumber(m_bankTable, row, 3, bank.readCount + bank.writeCount);
        }
        m_bankTable->resizeColumnsToContents();

        m_memoryTable->setRowCount(m_profile.memory.size());
        for (int row = 0; row < m_profile.memory.size(); ++row) {
            const auto& memory = m_profile.memory.at(row);
            m_memoryTable->setItem(row, 0, new QTableWidgetItem(QStringLiteral("[%1-%2]").arg(memory.bank).arg(memory.index)));
            if (memory.logicalAddress >= 0) {
                setTableNumber(m_memoryTable, row, 1, memory.logicalAddress);
                m_memoryTable->setItem(row, 2,
                                       new QTableWidgetItem(QStringLiteral("0x%1").arg(memory.logicalAddress, 0, 16).toUpper()));
            } else {
                m_memoryTable->setItem(row, 1, new QTableWidgetItem(QStringLiteral("-")));
                m_memoryTable->setItem(row, 2, new QTableWidgetItem(QStringLiteral("-")));
            }
            m_memoryTable->setItem(row, 3, new QTableWidgetItem(memory.value));
        }
        m_memoryTable->resizeColumnsToContents();
        m_memoryTable->horizontalHeader()->setStretchLastSection(true);

        m_summaryLabel->setText(QStringLiteral("版本：%1    机器周期：%2    总时钟：%3    峰值活跃 PE：%4    内存结果：%5")
                                    .arg(m_profile.simulatorVersion.isEmpty() ? QStringLiteral("未知") : m_profile.simulatorVersion)
                                    .arg(m_profile.cycles.size())
                                    .arg(m_profile.totalClockCycles)
                                    .arg(m_profile.peakActivePeCount)
                                    .arg(m_profile.memory.size()));
        if (!m_profile.cycles.isEmpty()) {
            m_cycleTable->selectRow(0);
        } else {
            m_peTable->setRowCount(0);
        }
    }

    void updatePeTable()
    {
        const int row = m_cycleTable->currentRow();
        if (row < 0 || row >= m_profile.cycles.size()) {
            m_peTable->setRowCount(0);
            return;
        }
        const auto& records = m_profile.cycles.at(row).peRecords;
        m_peTable->setRowCount(records.size());
        for (int peRow = 0; peRow < records.size(); ++peRow) {
            const auto& record = records.at(peRow);
            setTableNumber(m_peTable, peRow, 0, record.pe);
            setTableNumber(m_peTable, peRow, 1, record.step);
            m_peTable->setItem(peRow, 2, new QTableWidgetItem(record.details));
        }
        m_peTable->resizeColumnsToContents();
        m_peTable->horizontalHeader()->setStretchLastSection(true);
    }

    static void setTableNumber(QTableWidget* table, int row, int column, qint64 value)
    {
        if (value < 0) {
            table->setItem(row, column, new QTableWidgetItem(QStringLiteral("-")));
            return;
        }
        auto* item = new QTableWidgetItem;
        item->setData(Qt::DisplayRole, value);
        table->setItem(row, column, item);
    }

    QLineEdit* const m_workingDirectoryEdit;
    QLineEdit* const m_executableEdit;
    QLabel* m_executableStatus = nullptr;
    QComboBox* const m_modeCombo;
    QPushButton* const m_runButton;
    QPushButton* const m_stopButton;
    QPushButton* const m_validateButton;
    QPushButton* const m_syntaxButton;
    QPushButton* const m_loadResultButton;
    QPushButton* const m_openDirectoryButton;
    QLabel* const m_statusLabel;
    QLabel* const m_summaryLabel;
    QTableWidget* const m_cycleTable;
    QTableWidget* const m_peTable;
    QTableWidget* const m_bankTable;
    QTableWidget* const m_memoryTable;
    QPlainTextEdit* const m_rawResult;
    QPlainTextEdit* const m_console;
    QProcess* const m_process;
    QVector<FileField> m_fileFields;
    GrepSimulator::Profile m_profile;
    QElapsedTimer m_elapsed;
    bool m_syntaxOnly = false;
    bool m_stopRequested = false;
};

class GrepSimulatorPlugin : public KDevelop::IPlugin
{
    Q_OBJECT

public:
    GrepSimulatorPlugin(QObject* parent, const KPluginMetaData& metaData, const QVariantList&)
        : KDevelop::IPlugin(QStringLiteral("kdevgrepsimulator"), parent, metaData)
        , m_factory(new ToolViewFactory)
    {
        setXMLFile(QStringLiteral("kdevgrepsimulator.rc"));
        core()->uiController()->addToolView(m_toolViewName, m_factory, KDevelop::IUiController::Create);

        // Plugins can be initialized before the main-window areas have restored their
        // saved layout. Retry after restoration so a newly installed tool view gets a
        // bottom-panel button even when it is not present in the saved session yet.
        auto createToolView = [this]() {
            core()->uiController()->findToolView(m_toolViewName, m_factory, KDevelop::IUiController::Create);
        };
        QTimer::singleShot(0, this, createToolView);
        QTimer::singleShot(500, this, createToolView);
        QTimer::singleShot(2000, this, createToolView);
        QTimer::singleShot(5000, this, createToolView);

        auto* showAction = actionCollection()->addAction(QStringLiteral("show_grep_simulator"));
        showAction->setIcon(QIcon::fromTheme(QStringLiteral("media-playback-start")));
        showAction->setText(QStringLiteral("GReP 模拟器..."));
        showAction->setToolTip(QStringLiteral("打开 GReP 模拟器面板"));
        connect(showAction, &QAction::triggered, this, &GrepSimulatorPlugin::showToolView);

        KConfigGroup config(KSharedConfig::openConfig(), QStringLiteral("GrepSimulator"));
        if (!config.readEntry(QStringLiteral("ToolViewIntroduced"), false)) {
            config.writeEntry(QStringLiteral("ToolViewIntroduced"), true);
            config.sync();
            QTimer::singleShot(700, this, &GrepSimulatorPlugin::showToolView);
        }
    }

    void unload() override
    {
        core()->uiController()->removeToolView(m_factory);
    }

private:
    void showToolView()
    {
        core()->uiController()->findToolView(m_toolViewName, m_factory, KDevelop::IUiController::CreateAndRaise);
    }

    class ToolViewFactory : public KDevelop::IToolViewFactory
    {
    public:
        QWidget* create(QWidget* parent = nullptr) override
        {
            return new GrepSimulatorView(parent);
        }

        Qt::DockWidgetArea defaultPosition() const override
        {
            return Qt::BottomDockWidgetArea;
        }

        QString id() const override
        {
            return QStringLiteral("org.rrise.GrepSimulator");
        }
    };

    ToolViewFactory* const m_factory;
    const QString m_toolViewName = QStringLiteral("GReP 模拟器");
};

}

K_PLUGIN_FACTORY_WITH_JSON(GrepSimulatorFactory, "kdevgrepsimulator.json", registerPlugin<GrepSimulatorPlugin>();)

#include "grepsimulatorplugin.moc"
