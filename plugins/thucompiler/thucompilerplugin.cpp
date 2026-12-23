/*
    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "thucompilerutils.h"

#include <interfaces/icore.h>
#include <interfaces/iplugin.h>
#include <interfaces/iproject.h>
#include <interfaces/iprojectcontroller.h>
#include <interfaces/iuicontroller.h>
#include <util/path.h>

#include <KConfigGroup>
#include <KLocalizedString>
#include <KPluginFactory>
#include <KSharedConfig>

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStyle>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <limits>
#include <memory>
#include <utility>

class ThuCompilerPlugin;

enum class CompileMode
{
    Fft,
    Ifft,
    Thc,
};

class ModeCard : public QFrame
{
    Q_OBJECT

public:
    ModeCard(const QString& title, const QString& glyph, const QString& line1, const QString& line2, QWidget* parent = nullptr)
        : QFrame(parent)
        , m_radio(new QRadioButton(this))
    {
        setObjectName(QStringLiteral("modeCard"));
        setFrameShape(QFrame::StyledPanel);
        setCursor(Qt::PointingHandCursor);

        auto* titleLabel = new QLabel(title, this);
        titleLabel->setObjectName(QStringLiteral("modeTitle"));
        auto* glyphLabel = new QLabel(glyph, this);
        glyphLabel->setObjectName(QStringLiteral("modeGlyph"));
        glyphLabel->setAlignment(Qt::AlignCenter);
        auto* detailLabel = new QLabel(line1 + QLatin1Char('\n') + line2, this);
        detailLabel->setAlignment(Qt::AlignCenter);

        auto* titleRow = new QHBoxLayout;
        titleRow->addWidget(m_radio);
        titleRow->addWidget(titleLabel);
        titleRow->addStretch();

        auto* layout = new QVBoxLayout(this);
        layout->addLayout(titleRow);
        layout->addWidget(glyphLabel, 1);
        layout->addWidget(detailLabel);
    }

    QRadioButton* radio() const
    {
        return m_radio;
    }

Q_SIGNALS:
    void selected();

protected:
    void mousePressEvent(QMouseEvent* event) override
    {
        m_radio->setChecked(true);
        Q_EMIT selected();
        QFrame::mousePressEvent(event);
    }

private:
    QRadioButton* const m_radio;
};

class ThuCompilerView : public QWidget
{
    Q_OBJECT

public:
    explicit ThuCompilerView(QWidget* parent = nullptr)
        : QWidget(parent)
        , m_modeGroup(new QButtonGroup(this))
        , m_fileList(new QListWidget(this))
        , m_editor(new QPlainTextEdit(this))
        , m_output(new QPlainTextEdit(this))
        , m_statusLabel(new QLabel(this))
        , m_optionStack(new QStackedWidget(this))
        , m_optCombo(new QComboBox(this))
        , m_fftPotSpin(new QSpinBox(this))
        , m_ifftPotSpin(new QSpinBox(this))
        , m_fftModeCombo(new QComboBox(this))
        , m_ifftModeCombo(new QComboBox(this))
        , m_outputDirEdit(new QPlainTextEdit(this))
        , m_compilerRootLabel(new QLabel(this))
        , m_compileButton(new QPushButton(QStringLiteral("开始编译"), this))
        , m_saveButton(new QPushButton(QStringLiteral("保存"), this))
        , m_formatButton(new QPushButton(QStringLiteral("格式化"), this))
        , m_addFileButton(new QPushButton(QStringLiteral("添加文件"), this))
        , m_removeFileButton(new QPushButton(QStringLiteral("移除"), this))
        , m_clearOutputButton(new QPushButton(QStringLiteral("清空"), this))
        , m_copyOutputButton(new QPushButton(QStringLiteral("复制"), this))
        , m_openOutputDirButton(new QPushButton(QStringLiteral("打开输出目录"), this))
        , m_fullscreenButton(new QPushButton(QStringLiteral("全屏"), this))
        , m_changeCompilerButton(new QPushButton(QStringLiteral("选择..."), this))
        , m_chooseOutputDirButton(new QPushButton(QStringLiteral("选择..."), this))
        , m_process(new QProcess(this))
    {
        buildUi();
        readSettings();
        updateCompilerRootLabel();
        updateModeUi();

        connect(m_fileList, &QListWidget::currentRowChanged, this, &ThuCompilerView::loadSelectedFile);
        connect(m_addFileButton, &QPushButton::clicked, this, &ThuCompilerView::addFiles);
        connect(m_removeFileButton, &QPushButton::clicked, this, &ThuCompilerView::removeSelectedFile);
        connect(m_saveButton, &QPushButton::clicked, this, &ThuCompilerView::saveCurrentFile);
        connect(m_formatButton, &QPushButton::clicked, this, &ThuCompilerView::formatCurrentFile);
        connect(m_compileButton, &QPushButton::clicked, this, &ThuCompilerView::compile);
        connect(m_clearOutputButton, &QPushButton::clicked, m_output, &QPlainTextEdit::clear);
        connect(m_copyOutputButton, &QPushButton::clicked, this, [this]() {
            QApplication::clipboard()->setText(m_output->toPlainText());
        });
        connect(m_openOutputDirButton, &QPushButton::clicked, this, &ThuCompilerView::openOutputDirectory);
        connect(m_fullscreenButton, &QPushButton::clicked, this, &ThuCompilerView::toggleFullScreen);
        connect(m_changeCompilerButton, &QPushButton::clicked, this, &ThuCompilerView::chooseCompilerRoot);
        connect(m_chooseOutputDirButton, &QPushButton::clicked, this, &ThuCompilerView::chooseOutputDirectory);
        connect(m_modeGroup, &QButtonGroup::idClicked, this, [this](int id) {
            m_mode = static_cast<CompileMode>(id);
            updateModeUi();
        });
        connect(m_process, &QProcess::readyReadStandardOutput, this, &ThuCompilerView::readProcessOutput);
        connect(m_process, &QProcess::readyReadStandardError, this, &ThuCompilerView::readProcessOutput);
        connect(m_process, &QProcess::finished, this, &ThuCompilerView::processFinished);
        connect(m_process, &QProcess::errorOccurred, this, &ThuCompilerView::processError);
    }

    ~ThuCompilerView() override
    {
        writeSettings();
        if (m_process->state() != QProcess::NotRunning) {
            m_process->kill();
            m_process->waitForFinished(1000);
        }
    }

protected:
    void changeEvent(QEvent* event) override
    {
        QWidget::changeEvent(event);
        if (!m_applyingThemeStyleSheet
            && (event->type() == QEvent::ApplicationPaletteChange || event->type() == QEvent::PaletteChange)) {
            scheduleThemeStyleSheetUpdate();
        }
    }

private:
    void buildUi()
    {
        setObjectName(QStringLiteral("thuCompilerView"));
        applyThemeStyleSheet();

        auto* fftCard = new ModeCard(QStringLiteral("FFT 模式 (-FFT)"), QStringLiteral("~"), QStringLiteral("编译 FFT 相关电路"), QStringLiteral("输入 pot_num"), this);
        auto* ifftCard = new ModeCard(QStringLiteral("IFFT 模式 (-IFFT)"), QStringLiteral("≈"), QStringLiteral("编译 IFFT 相关电路"), QStringLiteral("输入 pot_num"), this);
        auto* thcCard = new ModeCard(QStringLiteral("THC 模式 (-THC)"), QStringLiteral("</>"), QStringLiteral("编译 THC 程序"), QStringLiteral("需要依赖 .c 文件"), this);

        m_modeGroup->addButton(fftCard->radio(), static_cast<int>(CompileMode::Fft));
        m_modeGroup->addButton(ifftCard->radio(), static_cast<int>(CompileMode::Ifft));
        m_modeGroup->addButton(thcCard->radio(), static_cast<int>(CompileMode::Thc));
        thcCard->radio()->setChecked(true);
        connect(fftCard, &ModeCard::selected, this, [this]() {
            m_mode = CompileMode::Fft;
            updateModeUi();
        });
        connect(ifftCard, &ModeCard::selected, this, [this]() {
            m_mode = CompileMode::Ifft;
            updateModeUi();
        });
        connect(thcCard, &ModeCard::selected, this, [this]() {
            m_mode = CompileMode::Thc;
            updateModeUi();
        });

        auto* modeLayout = new QHBoxLayout;
        modeLayout->addWidget(fftCard);
        modeLayout->addWidget(ifftCard);
        modeLayout->addWidget(thcCard);

        auto* fileButtons = new QHBoxLayout;
        fileButtons->addWidget(m_addFileButton);
        fileButtons->addWidget(m_removeFileButton);

        auto* filePanel = new QVBoxLayout;
        filePanel->addLayout(fileButtons);
        filePanel->addWidget(m_fileList, 1);

        auto* editorActions = new QHBoxLayout;
        editorActions->addStretch();
        editorActions->addWidget(m_saveButton);
        editorActions->addWidget(m_formatButton);

        m_editor->setLineWrapMode(QPlainTextEdit::NoWrap);
        m_editor->setTabStopDistance(fontMetrics().horizontalAdvance(QLatin1Char(' ')) * 4);

        auto* editorPanel = new QVBoxLayout;
        editorPanel->addLayout(editorActions);
        editorPanel->addWidget(m_editor, 1);

        auto* sourceLayout = new QHBoxLayout;
        sourceLayout->addLayout(filePanel, 1);
        sourceLayout->addLayout(editorPanel, 4);

        auto* sourceGroup = new QGroupBox(QStringLiteral("源码编辑"), this);
        sourceGroup->setLayout(sourceLayout);

        auto* outputActions = new QHBoxLayout;
        outputActions->addWidget(new QLabel(QStringLiteral("编译输出"), this));
        outputActions->addStretch();
        outputActions->addWidget(m_clearOutputButton);
        outputActions->addWidget(m_copyOutputButton);
        outputActions->addWidget(m_openOutputDirButton);

        m_output->setReadOnly(true);
        m_output->setLineWrapMode(QPlainTextEdit::NoWrap);
        m_output->setMaximumBlockCount(5000);

        auto* titleRow = new QHBoxLayout;
        titleRow->addWidget(new QLabel(QStringLiteral("编译配置"), this));
        titleRow->addStretch();
        m_compileButton->setObjectName(QStringLiteral("primaryButton"));
        titleRow->addWidget(m_compileButton);
        titleRow->addWidget(m_fullscreenButton);

        auto* mainColumn = new QVBoxLayout;
        mainColumn->addLayout(titleRow);
        mainColumn->addLayout(modeLayout);
        mainColumn->addWidget(sourceGroup, 3);
        mainColumn->addLayout(outputActions);
        mainColumn->addWidget(m_statusLabel);
        mainColumn->addWidget(m_output, 1);

        auto* sidePanel = new QFrame(this);
        sidePanel->setObjectName(QStringLiteral("sidePanel"));
        auto* sideLayout = new QVBoxLayout(sidePanel);
        sideLayout->addWidget(new QLabel(QStringLiteral("编译选项"), this));
        sideLayout->addWidget(m_optionStack);
        sideLayout->addSpacing(8);
        sideLayout->addWidget(new QLabel(QStringLiteral("输出目录"), this));
        m_outputDirEdit->setFixedHeight(50);
        m_outputDirEdit->setLineWrapMode(QPlainTextEdit::NoWrap);
        sideLayout->addWidget(m_outputDirEdit);
        sideLayout->addWidget(m_chooseOutputDirButton);
        sideLayout->addSpacing(8);
        sideLayout->addWidget(new QLabel(QStringLiteral("编译器目录"), this));
        m_compilerRootLabel->setWordWrap(true);
        sideLayout->addWidget(m_compilerRootLabel);
        sideLayout->addWidget(m_changeCompilerButton);
        sideLayout->addStretch();

        setupOptionPages();

        m_contentWidget = new QWidget(this);
        auto* content = new QHBoxLayout(m_contentWidget);
        content->setContentsMargins(0, 0, 0, 0);
        content->addLayout(mainColumn, 5);
        content->addWidget(sidePanel, 1);

        m_rootLayout = new QHBoxLayout(this);
        m_rootLayout->setContentsMargins(12, 12, 12, 12);
        m_rootLayout->addWidget(m_contentWidget, 1);
    }

    void applyThemeStyleSheet()
    {
        if (m_applyingThemeStyleSheet) {
            return;
        }
        m_applyingThemeStyleSheet = true;

        const QPalette palette = QApplication::palette();
        const bool dark = palette.color(QPalette::Window).lightness() < palette.color(QPalette::WindowText).lightness();
        if (dark) {
            setStyleSheet(QStringLiteral(
                "#thuCompilerView { background: #1e1e1e; color: #d4d4d4; }"
                "#thuCompilerView QLabel { color: #d4d4d4; }"
                "#modeCard { border: 1px solid #3c3c3c; border-radius: 8px; background: #252526; color: #d4d4d4; }"
                "#modeCard:hover { border-color: #007acc; background: #2a2d2e; }"
                "#modeTitle { font-weight: 600; }"
                "#modeGlyph { color: #4fc1ff; font-size: 42px; font-weight: 600; }"
                "#sidePanel { border-left: 1px solid #3c3c3c; background: #252526; color: #cccccc; }"
                "#outputTitle { font-weight: 600; }"
                "#successBanner { background: #143d25; border: 1px solid #287a3e; color: #89d185; border-radius: 6px; padding: 8px; }"
                "#warningBanner { background: #4a3b16; border: 1px solid #8a6d1d; color: #f4d47a; border-radius: 6px; padding: 8px; }"
                "QGroupBox { border: 1px solid #3c3c3c; border-radius: 6px; margin-top: 10px; color: #d4d4d4; }"
                "QGroupBox::title { subcontrol-origin: margin; left: 8px; padding: 0 4px; color: #d4d4d4; }"
                "QCheckBox, QRadioButton { color: #d4d4d4; }"
                "QPushButton { min-height: 26px; background: #3c3c3c; color: #cccccc; border: 1px solid #555555; border-radius: 4px; padding: 4px 10px; }"
                "QPushButton:hover { background: #4b4b4b; border-color: #6b6b6b; }"
                "QPushButton:disabled { background: #2d2d30; color: #6a6a6a; border-color: #3c3c3c; }"
                "QPushButton#primaryButton { background: #0e639c; color: #ffffff; border: 0; border-radius: 4px; padding: 8px 16px; }"
                "QPushButton#primaryButton:hover { background: #1177bb; }"
                "QPushButton#primaryButton:disabled { background: #264f78; color: #9fbdd2; }"
                "QListWidget { background: #1e1e1e; color: #d4d4d4; border: 1px solid #3c3c3c; border-radius: 6px; }"
                "QListWidget::item { padding: 3px 4px; }"
                "QListWidget::item:selected { background: #264f78; color: #ffffff; }"
                "QListWidget::item:hover { background: #2a2d2e; }"
                "QPlainTextEdit { background: #1e1e1e; color: #d4d4d4; selection-background-color: #264f78; selection-color: #ffffff; border: 1px solid #3c3c3c; border-radius: 6px; }"
                "QComboBox, QSpinBox { background: #3c3c3c; color: #cccccc; border: 1px solid #555555; border-radius: 4px; padding: 4px 8px; }"
                "QComboBox:hover, QSpinBox:hover { border-color: #6b6b6b; }"
                "QComboBox QAbstractItemView { background: #252526; color: #d4d4d4; selection-background-color: #264f78; selection-color: #ffffff; border: 1px solid #3c3c3c; }"));
            m_applyingThemeStyleSheet = false;
            return;
        }

        setStyleSheet(QStringLiteral(
            "#thuCompilerView { background: #ffffff; }"
            "#modeCard { border: 1px solid #d9dde7; border-radius: 8px; background: #ffffff; }"
            "#modeCard:hover { border-color: #6d3cc8; background: #fbf8ff; }"
            "#modeTitle { font-weight: 600; }"
            "#modeGlyph { color: #6d3cc8; font-size: 42px; font-weight: 600; }"
            "#sidePanel { border-left: 1px solid #d9dde7; background: #fbfbfd; }"
            "#outputTitle { font-weight: 600; }"
            "#successBanner { background: #eef8ee; border: 1px solid #cae8ca; color: #2b8a3e; border-radius: 6px; padding: 8px; }"
            "#warningBanner { background: #fff8df; border: 1px solid #e4c65a; color: #8a6500; border-radius: 6px; padding: 8px; }"
            "QPushButton { min-height: 26px; }"
            "QPushButton#primaryButton { background: #673ab7; color: white; border: 0; border-radius: 4px; padding: 8px 16px; }"
            "QPushButton#primaryButton:disabled { background: #b8acd2; }"
            "QListWidget { border: 1px solid #d9dde7; border-radius: 6px; }"
            "QListWidget::item:selected { background: #f6edbd; color: #222; }"
            "QPlainTextEdit { border: 1px solid #d9dde7; border-radius: 6px; }"));
        m_applyingThemeStyleSheet = false;
    }

    void scheduleThemeStyleSheetUpdate()
    {
        if (m_themeStyleSheetUpdatePending) {
            return;
        }

        m_themeStyleSheetUpdatePending = true;
        QTimer::singleShot(0, this, [this] {
            applyThemeStyleSheet();
            m_themeStyleSheetUpdatePending = false;
        });
    }

    void setupOptionPages()
    {
        auto makePotPage = [this](QSpinBox* spinBox, QComboBox* modeCombo, const QString& labelText) {
            auto* page = new QWidget(this);
            auto* layout = new QVBoxLayout(page);
            spinBox->setRange(1, std::numeric_limits<int>::max());
            spinBox->setValue(1024);
            spinBox->setKeyboardTracking(false);
            layout->addWidget(new QLabel(labelText, page));
            layout->addWidget(spinBox);
            modeCombo->addItem(QStringLiteral("Int"), QStringLiteral("Int"));
            modeCombo->addItem(QStringLiteral("Fp"), QStringLiteral("Fp"));
            layout->addWidget(new QLabel(QStringLiteral("数据模式"), page));
            layout->addWidget(modeCombo);
            layout->addStretch();
            return page;
        };

        auto* thcPage = new QWidget(this);
        auto* thcLayout = new QVBoxLayout(thcPage);
        m_optCombo->addItem(QStringLiteral("-O1 (优化等级 1)"), QStringLiteral("-O1"));
        m_optCombo->addItem(QStringLiteral("-O2 (优化等级 2)"), QStringLiteral("-O2"));
        thcLayout->addWidget(new QLabel(QStringLiteral("优化等级"), thcPage));
        thcLayout->addWidget(m_optCombo);
        auto* genMiddle = new QCheckBox(QStringLiteral("保留中间文件"), thcPage);
        genMiddle->setEnabled(false);
        auto* showDetails = new QCheckBox(QStringLiteral("显示编译详情"), thcPage);
        showDetails->setChecked(true);
        showDetails->setEnabled(false);
        thcLayout->addWidget(genMiddle);
        thcLayout->addWidget(showDetails);
        thcLayout->addStretch();

        m_optionStack->addWidget(makePotPage(m_fftPotSpin, m_fftModeCombo, QStringLiteral("FFT pot_num")));
        m_optionStack->addWidget(makePotPage(m_ifftPotSpin, m_ifftModeCombo, QStringLiteral("IFFT pot_num")));
        m_optionStack->addWidget(thcPage);
    }

    QString defaultProjectDirectory() const
    {
        const auto projects = KDevelop::ICore::self()->projectController()->projects();
        if (!projects.isEmpty()) {
            return projects.first()->path().toLocalFile();
        }
        const QString docs = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        return docs.isEmpty() ? QDir::homePath() : docs;
    }

    void readSettings()
    {
        const KConfigGroup config(KSharedConfig::openConfig(), QStringLiteral("ThuCompiler"));
        m_compilerRoot = config.readEntry("CompilerRoot", QString());
        resolveCompilerRoot();
        m_outputDirectory = config.readEntry("OutputDirectory", QDir(defaultProjectDirectory()).filePath(QStringLiteral("thu-compiler-output")));
        m_outputDirEdit->setPlainText(QDir::toNativeSeparators(m_outputDirectory));
        m_optCombo->setCurrentIndex(config.readEntry("OptimizationIndex", 0));
        m_fftPotSpin->setValue(config.readEntry("FftPotNum", 1024));
        m_ifftPotSpin->setValue(config.readEntry("IfftPotNum", 1024));
        m_fftModeCombo->setCurrentIndex(config.readEntry("FftModeIndex", 0));
        m_ifftModeCombo->setCurrentIndex(config.readEntry("IfftModeIndex", 0));
    }

    void writeSettings() const
    {
        KConfigGroup config(KSharedConfig::openConfig(), QStringLiteral("ThuCompiler"));
        config.writeEntry("CompilerRoot", m_compilerRoot);
        config.writeEntry("OutputDirectory", normalizedOutputDirectory());
        config.writeEntry("OptimizationIndex", m_optCombo->currentIndex());
        config.writeEntry("FftPotNum", m_fftPotSpin->value());
        config.writeEntry("IfftPotNum", m_ifftPotSpin->value());
        config.writeEntry("FftModeIndex", m_fftModeCombo->currentIndex());
        config.writeEntry("IfftModeIndex", m_ifftModeCombo->currentIndex());
        config.sync();
    }

    void resolveCompilerRoot()
    {
        const QString appDir = QCoreApplication::applicationDirPath();
        const QStringList candidates = {
            m_compilerRoot,
            qEnvironmentVariable("THU_COMPILER_ROOT"),
            QDir(appDir).absoluteFilePath(QStringLiteral("../thu-compiler")),
            QDir(appDir).absoluteFilePath(QStringLiteral("../../thu-compiler")),
        };
        const QString root = ThuCompiler::findCompiler(candidates);
        if (!m_compilerRoot.isEmpty() && root != m_compilerRoot) {
            const QString problem = ThuCompiler::compilerProblem(m_compilerRoot);
            if (!problem.isEmpty()) {
                appendOutput(QStringLiteral("[WARN] 已跳过无效编译器目录 %1：%2\n").arg(m_compilerRoot, problem));
            }
        }
        m_compilerRoot = root;
    }

    QString compileBatPath() const
    {
        return QDir(m_compilerRoot).filePath(QStringLiteral("compile.bat"));
    }

    QString normalizedOutputDirectory() const
    {
        QString text = m_outputDirEdit->toPlainText().trimmed();
        if (text.isEmpty()) {
            text = QDir(defaultProjectDirectory()).filePath(QStringLiteral("thu-compiler-output"));
        }
        return QDir::cleanPath(QDir::fromNativeSeparators(text));
    }

    static QString quoteCmdArg(const QString& value)
    {
        QString escaped = QDir::toNativeSeparators(value);
        escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
        return QLatin1Char('"') + escaped + QLatin1Char('"');
    }

private Q_SLOTS:
    void addFiles()
    {
        const QStringList files = QFileDialog::getOpenFileNames(this,
                                                                QStringLiteral("选择 C 源文件"),
                                                                defaultProjectDirectory(),
                                                                QStringLiteral("C Source (*.c);;All Files (*)"));
        for (const QString& file : files) {
            addFile(file);
        }
        if (m_fileList->currentRow() < 0 && m_fileList->count() > 0) {
            m_fileList->setCurrentRow(0);
        }
    }

    void addFile(const QString& filePath)
    {
        const QString clean = QDir::cleanPath(filePath);
        for (int i = 0; i < m_fileList->count(); ++i) {
            if (m_fileList->item(i)->data(Qt::UserRole).toString().compare(clean, Qt::CaseInsensitive) == 0) {
                return;
            }
        }

        auto* item = new QListWidgetItem(QFileInfo(clean).fileName(), m_fileList);
        item->setToolTip(QDir::toNativeSeparators(clean));
        item->setData(Qt::UserRole, clean);
    }

    void removeSelectedFile()
    {
        delete m_fileList->takeItem(m_fileList->currentRow());
    }

    void loadSelectedFile()
    {
        const QString filePath = currentFilePath();
        m_editor->clear();
        if (filePath.isEmpty()) {
            return;
        }

        QFile file(filePath);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            appendOutput(QStringLiteral("[ERROR] 无法打开文件：%1\n").arg(file.errorString()));
            return;
        }
        m_editor->setPlainText(QString::fromUtf8(file.readAll()));
    }

    bool saveCurrentFile()
    {
        const QString filePath = currentFilePath();
        if (filePath.isEmpty()) {
            return true;
        }

        QFile file(filePath);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
            appendOutput(QStringLiteral("[ERROR] 无法保存文件：%1\n").arg(file.errorString()));
            return false;
        }

        QTextStream stream(&file);
        stream << m_editor->toPlainText();
        appendOutput(QStringLiteral("[INFO] 已保存：%1\n").arg(QDir::toNativeSeparators(filePath)));
        return true;
    }

    void formatCurrentFile()
    {
        QString text = m_editor->toPlainText();
        text.replace(QStringLiteral("\t"), QStringLiteral("    "));
        m_editor->setPlainText(text);
    }

    void chooseCompilerRoot()
    {
        const QString directory = QFileDialog::getExistingDirectory(this,
                                                                    QStringLiteral("选择 THU Compiler 目录"),
                                                                    m_compilerRoot.isEmpty() ? defaultProjectDirectory() : m_compilerRoot);
        if (directory.isEmpty()) {
            return;
        }
        const QString problem = ThuCompiler::compilerProblem(directory);
        if (!problem.isEmpty()) {
            appendOutput(QStringLiteral("[ERROR] 无法使用 %1：%2。已保留原编译器设置。\n").arg(directory, problem));
            return;
        }
        m_compilerRoot = QDir::cleanPath(directory);
        updateCompilerRootLabel();
        writeSettings();
    }

    void chooseOutputDirectory()
    {
        const QString directory = QFileDialog::getExistingDirectory(this,
                                                                    QStringLiteral("选择输出目录"),
                                                                    normalizedOutputDirectory());
        if (directory.isEmpty()) {
            return;
        }
        m_outputDirectory = QDir::cleanPath(directory);
        m_outputDirEdit->setPlainText(QDir::toNativeSeparators(m_outputDirectory));
        writeSettings();
    }

    void compile()
    {
        if (m_process->state() != QProcess::NotRunning) {
            appendOutput(QStringLiteral("[WARN] 编译进程正在运行。\n"));
            return;
        }
        m_statusLabel->clear();
        resolveCompilerRoot();
        updateCompilerRootLabel();
        if (m_compilerRoot.isEmpty()) {
            appendOutput(QStringLiteral("[ERROR] 未找到可用的 THU 编译器，请选择包含 compile.bat 和完整工具链的目录。\n"));
            setStatus(false);
            return;
        }
        if (m_mode == CompileMode::Thc && !saveCurrentFile()) {
            setStatus(false);
            return;
        }

        const QString outputDir = QDir(normalizedOutputDirectory()).absolutePath();
        m_runOutputDir = outputDir;
        QDir().mkpath(outputDir);
        if (!QFileInfo(outputDir).isDir()) {
            appendOutput(QStringLiteral("[ERROR] 输出目录无效：%1\n").arg(QDir::toNativeSeparators(outputDir)));
            setStatus(false);
            return;
        }

        m_expectedHeaderPaths.clear();
        m_expectedReportPaths.clear();
        m_expectedTexPaths.clear();
        m_usedO1Fallback = false;
        QStringList args;
        if (m_mode != CompileMode::Thc) {
            // compile.bat scans log*.tex. Never let it convert a previous run's files.
            m_fftWork = std::make_unique<QTemporaryDir>(QDir(outputDir).filePath(QStringLiteral(".rrise-fft-XXXXXX")));
            if (!m_fftWork->isValid()) {
                appendOutput(QStringLiteral("[ERROR] 无法创建临时编译目录：%1\n").arg(m_fftWork->errorString()));
                m_fftWork.reset();
                setStatus(false);
                return;
            }
            const bool inverse = m_mode == CompileMode::Ifft;
            m_transform = inverse ? QStringLiteral("IFFT") : QStringLiteral("FFT");
            m_points = (inverse ? m_ifftPotSpin : m_fftPotSpin)->value();
            args = {QStringLiteral("/d"), QStringLiteral("/c"), QStringLiteral("call"), QDir::toNativeSeparators(compileBatPath()),
                    QLatin1Char('-') + m_transform, QString::number(m_points), QStringLiteral("-mode"),
                    (inverse ? m_ifftModeCombo : m_fftModeCombo)->currentData().toString()};
        } else {
            QStringList files;
            for (int i = 0; i < m_fileList->count(); ++i) {
                const QString file = m_fileList->item(i)->data(Qt::UserRole).toString();
                if (!QFileInfo::exists(file)) {
                    appendOutput(QStringLiteral("[ERROR] 文件不存在：%1\n").arg(QDir::toNativeSeparators(file)));
                    return;
                }
                files << file;
            }
            if (files.isEmpty()) {
                appendOutput(QStringLiteral("[ERROR] THC 模式需要至少添加一个 .c 文件。\n"));
                return;
            }
            const QString opt = m_optCombo->currentData().toString();
            m_compileScriptPath = QDir(outputDir).filePath(QStringLiteral(".rrise_thu_compile.cmd"));

            QStringList scriptLines;
            scriptLines << QStringLiteral("@echo off");
            scriptLines << QStringLiteral("setlocal");
            for (const QString& file : std::as_const(files)) {
                const QString baseName = QFileInfo(file).completeBaseName();
                const QString texPath = QDir(outputDir).filePath(baseName + QStringLiteral(".tex"));
                const QString headerPath = QDir(outputDir).filePath(baseName + QStringLiteral(".h"));
                m_expectedTexPaths << texPath;
                m_expectedHeaderPaths << headerPath;
                m_expectedReportPaths << QDir(outputDir).filePath(baseName + QStringLiteral(".report"));

                // Remove stale artifacts so a failed backend cannot be mistaken for a successful build.
                scriptLines << QStringLiteral("if exist %1 del /f /q %1").arg(quoteCmdArg(texPath));
                scriptLines << QStringLiteral("if exist %1 del /f /q %1").arg(quoteCmdArg(headerPath));
                scriptLines << QStringLiteral("if exist %1 del /f /q %1").arg(quoteCmdArg(m_expectedReportPaths.back()));
            }
            scriptLines << QStringLiteral("if exist %1 del /f /q %1").arg(quoteCmdArg(QDir(outputDir).filePath(QStringLiteral("Schedule.tex"))));
            scriptLines << QStringLiteral("if exist %1 del /f /q %1").arg(quoteCmdArg(QDir(outputDir).filePath(QStringLiteral("ConfigPack.h"))));
            scriptLines << QStringLiteral("if exist %1 del /f /q %1").arg(quoteCmdArg(QDir(outputDir).filePath(QStringLiteral("ConfigPack_sw.txt"))));
            scriptLines << QStringLiteral("call %1 -THC %2 %3")
                               .arg(quoteCmdArg(compileBatPath()), opt, quoteCmdArg(files.join(QStringLiteral(";"))));
            if (opt == QStringLiteral("-O2")) {
                scriptLines << QStringLiteral("if not errorlevel 1 exit /b 0");
                scriptLines << QStringLiteral("echo [WARN] THU Compiler O2 backend did not produce a complete configuration; retrying with O1.");
                for (const QString& texPath : std::as_const(m_expectedTexPaths)) {
                    scriptLines << QStringLiteral("if exist %1 del /f /q %1").arg(quoteCmdArg(texPath));
                }
                for (const QString& headerPath : std::as_const(m_expectedHeaderPaths)) {
                    scriptLines << QStringLiteral("if exist %1 del /f /q %1").arg(quoteCmdArg(headerPath));
                }
                for (const QString& reportPath : std::as_const(m_expectedReportPaths)) {
                    scriptLines << QStringLiteral("if exist %1 del /f /q %1").arg(quoteCmdArg(reportPath));
                }
                scriptLines << QStringLiteral("if exist %1 del /f /q %1").arg(quoteCmdArg(QDir(outputDir).filePath(QStringLiteral("Schedule.tex"))));
                scriptLines << QStringLiteral("if exist %1 del /f /q %1").arg(quoteCmdArg(QDir(outputDir).filePath(QStringLiteral("ConfigPack.h"))));
                scriptLines << QStringLiteral("if exist %1 del /f /q %1").arg(quoteCmdArg(QDir(outputDir).filePath(QStringLiteral("ConfigPack_sw.txt"))));
                scriptLines << QStringLiteral("call %1 -THC -O1 %2")
                                   .arg(quoteCmdArg(compileBatPath()), quoteCmdArg(files.join(QStringLiteral(";"))));
            }
            scriptLines << QStringLiteral("if errorlevel 1 exit /b %errorlevel%");
            scriptLines << QStringLiteral("exit /b 0");

            QFile scriptFile(m_compileScriptPath);
            if (!scriptFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
                appendOutput(QStringLiteral("[ERROR] 鏃犳硶鍒涘缓 THC 缂栬瘧鑴氭湰锛?1\n").arg(scriptFile.errorString()));
                return;
            }
            scriptFile.write(scriptLines.join(QStringLiteral("\r\n")).toLocal8Bit());
            scriptFile.write("\r\n");
            scriptFile.close();

            args = {QStringLiteral("/d"), QStringLiteral("/c"), QDir::toNativeSeparators(m_compileScriptPath)};
        }

        appendOutput(QStringLiteral("\n[INFO] 编译器：%1\n").arg(QDir::toNativeSeparators(compileBatPath())));
        const QString workDir = m_fftWork ? m_fftWork->path() : outputDir;
        appendOutput(QStringLiteral("[INFO] 工作目录：%1\n").arg(QDir::toNativeSeparators(workDir)));
        appendOutput(QStringLiteral("[INFO] 命令：cmd.exe %1\n").arg(args.join(QLatin1Char(' '))));

        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        QStringList pathPrefixes;
        const QString texConvertorDir = QDir(m_compilerRoot).filePath(QStringLiteral("tex-convertor"));
        if (QFileInfo(texConvertorDir).isDir()) {
            pathPrefixes << QDir::toNativeSeparators(texConvertorDir);
        }
        const QString llvmBin = QDir(m_compilerRoot).filePath(QStringLiteral("llvm/bin"));
        if (QFileInfo(llvmBin).isDir()) {
            pathPrefixes << QDir::toNativeSeparators(llvmBin);
            appendOutput(QStringLiteral("[INFO] LLVM tools: %1\n").arg(QDir::toNativeSeparators(llvmBin)));
        }
        if (!pathPrefixes.isEmpty()) {
            const QString path = environment.value(QStringLiteral("PATH"));
            environment.insert(QStringLiteral("PATH"), pathPrefixes.join(QLatin1Char(';')) + QLatin1Char(';') + path);
        }

        m_process->setProgram(QStringLiteral("cmd.exe"));
        m_process->setArguments(args);
        m_process->setWorkingDirectory(workDir);
        m_process->setProcessEnvironment(environment);
        m_process->setProcessChannelMode(QProcess::MergedChannels);
        m_compileButton->setEnabled(false);
        m_compileButton->setText(QStringLiteral("编译中..."));
        m_process->start();
    }

    void readProcessOutput()
    {
        const QString output = QString::fromLocal8Bit(m_process->readAll());
        appendOutput(output);
        if (!m_usedO1Fallback && output.contains(QStringLiteral("[WARN] THU Compiler O2 backend did not produce a complete configuration; retrying with O1."))) {
            m_usedO1Fallback = true;
        }
    }

    void processFinished(int exitCode, QProcess::ExitStatus exitStatus)
    {
        readProcessOutput();
        bool ok = exitStatus == QProcess::NormalExit && exitCode == 0;
        if (m_fftWork) {
            const QDir work(m_fftWork->path());
            if (ok) {
                QString problem = ThuCompiler::validateFft(work, m_transform, m_points);
                if (problem.isEmpty()) {
                    problem = ThuCompiler::publishFft(work, QDir(m_runOutputDir));
                }
                if (!problem.isEmpty()) {
                    appendOutput(QStringLiteral("[ERROR] %1\n").arg(problem));
                    ok = false;
                }
            }
            if (!ok) {
                const auto logs = work.entryList({QStringLiteral("*_tex_convertor.log")}, QDir::Files | QDir::NoSymLinks);
                for (const auto& name : logs) {
                    QFile log(work.filePath(name));
                    if (log.open(QIODevice::ReadOnly)) {
                        appendOutput(QStringLiteral("[INFO] %1\n%2\n").arg(name, QString::fromLocal8Bit(log.read(4096))));
                    }
                }
            }
            m_fftWork.reset();
        }
        QStringList missingOutputs;
        if (ok) {
            for (const QString& headerPath : std::as_const(m_expectedHeaderPaths)) {
                if (!QFileInfo::exists(headerPath)) {
                    missingOutputs << headerPath;
                }
            }
            for (const QString& reportPath : std::as_const(m_expectedReportPaths)) {
                if (!QFileInfo::exists(reportPath)) {
                    missingOutputs << reportPath;
                }
            }
            for (const QString& texPath : std::as_const(m_expectedTexPaths)) {
                if (!QFileInfo::exists(texPath)) {
                    missingOutputs << texPath;
                }
            }
        }
        if (!missingOutputs.isEmpty()) {
            ok = false;
            appendOutput(QStringLiteral("[ERROR] THC output files were not generated:\n"));
            for (const QString& outputPath : std::as_const(missingOutputs)) {
                appendOutput(QStringLiteral("  %1\n").arg(QDir::toNativeSeparators(outputPath)));
            }
        }
        if (ok) {
            appendOutput(QStringLiteral("[INFO] 编译成功。\n"));
        } else if (exitCode != 0) {
            appendOutput(QStringLiteral("[ERROR] 编译失败，退出码：%1\n").arg(exitCode));
        } else {
            appendOutput(QStringLiteral("[ERROR] 编译失败，请检查上方错误信息。\n"));
        }
        removeCompileScript();
        setStatus(ok);
        m_compileButton->setEnabled(true);
        m_compileButton->setText(QStringLiteral("开始编译"));
        writeSettings();
    }

    void processError(QProcess::ProcessError error)
    {
        if (error == QProcess::FailedToStart) {
            m_fftWork.reset();
        }
        appendOutput(QStringLiteral("[ERROR] 无法启动编译进程：%1\n").arg(m_process->errorString()));
        m_compileButton->setEnabled(true);
        m_compileButton->setText(QStringLiteral("开始编译"));
        removeCompileScript();
        setStatus(false);
    }

    void openOutputDirectory()
    {
        const QString outputDir = normalizedOutputDirectory();
        QDir().mkpath(outputDir);
        QProcess::startDetached(QStringLiteral("explorer.exe"), {QDir::toNativeSeparators(outputDir)});
    }

    void removeCompileScript()
    {
        if (!m_compileScriptPath.isEmpty()) {
            QFile::remove(m_compileScriptPath);
            m_compileScriptPath.clear();
        }
    }

    void toggleFullScreen()
    {
        if (m_fullscreenDialog) {
            exitFullScreen();
        } else {
            enterFullScreen();
        }
    }

private:
    void enterFullScreen()
    {
        if (m_fullscreenDialog || !m_contentWidget || !m_rootLayout) {
            return;
        }

        m_fullscreenDialog = new QDialog(this);
        m_fullscreenDialog->setWindowTitle(QStringLiteral("THU Compiler"));
        auto* layout = new QHBoxLayout(m_fullscreenDialog);
        layout->setContentsMargins(12, 12, 12, 12);

        m_rootLayout->removeWidget(m_contentWidget);
        m_contentWidget->setParent(m_fullscreenDialog);
        layout->addWidget(m_contentWidget, 1);
        m_fullscreenButton->setText(QStringLiteral("退出全屏"));

        connect(m_fullscreenDialog, &QDialog::finished, this, [this]() {
            if (m_fullscreenDialog) {
                exitFullScreen();
            }
        });
        m_fullscreenDialog->showFullScreen();
    }

    void exitFullScreen()
    {
        if (!m_fullscreenDialog || !m_contentWidget || !m_rootLayout) {
            return;
        }

        QDialog* const dialog = m_fullscreenDialog;
        m_fullscreenDialog = nullptr;
        if (auto* dialogLayout = dialog->layout()) {
            dialogLayout->removeWidget(m_contentWidget);
        }
        m_contentWidget->setParent(this);
        m_rootLayout->addWidget(m_contentWidget, 1);
        m_fullscreenButton->setText(QStringLiteral("全屏"));
        dialog->hide();
        dialog->deleteLater();
    }

    QString currentFilePath() const
    {
        auto* item = m_fileList->currentItem();
        return item ? item->data(Qt::UserRole).toString() : QString();
    }

    void updateCompilerRootLabel()
    {
        if (!m_compilerRoot.isEmpty()) {
            m_compilerRootLabel->setText(QDir::toNativeSeparators(m_compilerRoot));
        } else {
            m_compilerRootLabel->setText(QStringLiteral("未找到可用的 THU 编译器"));
        }
    }

    void updateModeUi()
    {
        m_optionStack->setCurrentIndex(static_cast<int>(m_mode));
        const bool thc = m_mode == CompileMode::Thc;
        m_fileList->setEnabled(thc);
        m_editor->setEnabled(thc);
        m_addFileButton->setEnabled(thc);
        m_removeFileButton->setEnabled(thc);
        m_saveButton->setEnabled(thc);
        m_formatButton->setEnabled(thc);
    }

    void appendOutput(const QString& text)
    {
        m_output->moveCursor(QTextCursor::End);
        m_output->insertPlainText(text);
        m_output->moveCursor(QTextCursor::End);
    }

    void setStatus(bool success)
    {
        const QString outputDir = QDir::toNativeSeparators(m_runOutputDir);
        if (success) {
            if (m_usedO1Fallback) {
                m_statusLabel->setText(QStringLiteral("⚠ O2 后端失败，已回退到 O1 完成    输出目录：%1").arg(outputDir));
                m_statusLabel->setObjectName(QStringLiteral("warningBanner"));
            } else {
                m_statusLabel->setText(QStringLiteral("✓ 编译成功    输出目录：%1").arg(outputDir));
                m_statusLabel->setObjectName(QStringLiteral("successBanner"));
            }
        } else {
            m_statusLabel->setText(QStringLiteral("编译失败，请查看输出日志。"));
            m_statusLabel->setObjectName(QString());
        }
        m_statusLabel->style()->unpolish(m_statusLabel);
        m_statusLabel->style()->polish(m_statusLabel);
    }

    CompileMode m_mode = CompileMode::Thc;
    QButtonGroup* const m_modeGroup;
    QListWidget* const m_fileList;
    QPlainTextEdit* const m_editor;
    QPlainTextEdit* const m_output;
    QLabel* const m_statusLabel;
    QStackedWidget* const m_optionStack;
    QComboBox* const m_optCombo;
    QSpinBox* const m_fftPotSpin;
    QSpinBox* const m_ifftPotSpin;
    QComboBox* const m_fftModeCombo;
    QComboBox* const m_ifftModeCombo;
    QPlainTextEdit* const m_outputDirEdit;
    QLabel* const m_compilerRootLabel;
    QPushButton* const m_compileButton;
    QPushButton* const m_saveButton;
    QPushButton* const m_formatButton;
    QPushButton* const m_addFileButton;
    QPushButton* const m_removeFileButton;
    QPushButton* const m_clearOutputButton;
    QPushButton* const m_copyOutputButton;
    QPushButton* const m_openOutputDirButton;
    QPushButton* const m_fullscreenButton;
    QPushButton* const m_changeCompilerButton;
    QPushButton* const m_chooseOutputDirButton;
    QProcess* const m_process;
    QWidget* m_contentWidget = nullptr;
    QHBoxLayout* m_rootLayout = nullptr;
    QDialog* m_fullscreenDialog = nullptr;
    bool m_applyingThemeStyleSheet = false;
    bool m_themeStyleSheetUpdatePending = false;
    QString m_compilerRoot;
    QString m_outputDirectory;
    QString m_runOutputDir;
    std::unique_ptr<QTemporaryDir> m_fftWork;
    QString m_transform;
    int m_points = 0;
    QString m_compileScriptPath;
    QStringList m_expectedHeaderPaths;
    QStringList m_expectedReportPaths;
    QStringList m_expectedTexPaths;
    bool m_usedO1Fallback = false;
};

class ThuCompilerPlugin : public KDevelop::IPlugin
{
    Q_OBJECT

public:
    ThuCompilerPlugin(QObject* parent, const KPluginMetaData& metaData, const QVariantList&)
        : KDevelop::IPlugin(QStringLiteral("kdevthucompiler"), parent, metaData)
        , m_factory(new ThuCompilerToolViewFactory)
    {
        const QString toolViewName = QStringLiteral("THU Compiler");
        core()->uiController()->addToolView(toolViewName, m_factory, KDevelop::IUiController::Create);
        auto createThuCompilerView = [this, toolViewName]() {
            core()->uiController()->findToolView(toolViewName, m_factory, KDevelop::IUiController::Create);
        };
        QTimer::singleShot(0, this, createThuCompilerView);
        QTimer::singleShot(500, this, createThuCompilerView);
        QTimer::singleShot(2000, this, createThuCompilerView);
        QTimer::singleShot(5000, this, createThuCompilerView);
    }

    void unload() override
    {
        core()->uiController()->removeToolView(m_factory);
    }

private:
    class ThuCompilerToolViewFactory : public KDevelop::IToolViewFactory
    {
    public:
        QWidget* create(QWidget* parent = nullptr) override
        {
            return new ThuCompilerView(parent);
        }

        Qt::DockWidgetArea defaultPosition() const override
        {
            return Qt::BottomDockWidgetArea;
        }

        QString id() const override
        {
            return QStringLiteral("org.kdevelop.ThuCompiler");
        }
    };

    ThuCompilerToolViewFactory* const m_factory;
};

K_PLUGIN_FACTORY_WITH_JSON(ThuCompilerFactory, "kdevthucompiler.json", registerPlugin<ThuCompilerPlugin>();)

#include "thucompilerplugin.moc"
