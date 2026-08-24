/*
    SPDX-FileCopyrightText: 2010 Aleix Pol Gonzalez <aleixpol@kde.org>
    SPDX-FileCopyrightText: 2016 Igor Kushnir <igorkuo@gmail.com>
    SPDX-FileCopyrightText: 2026 RRISE developers

    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "standarddocumentationview.h"

#include "debug.h"
#include "documentationfindwidget.h"

#include <util/zoomcontroller.h>

#include <KConfigGroup>
#include <KSharedConfig>

#include <QContextMenuEvent>
#include <QFile>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QVBoxLayout>
#include <QWheelEvent>

using namespace KDevelop;

void StandardDocumentationView::registerCustomUrlSchemes()
{
}

class KDevelop::StandardDocumentationViewPrivate
{
public:
    ZoomController* zoomController = nullptr;
    IDocumentation::Ptr documentation;
    QTextBrowser* view = nullptr;
    QFont baseFont;
    bool delegateLinks = false;
};

StandardDocumentationView::StandardDocumentationView(DocumentationFindWidget* findWidget, QWidget* parent)
    : QWidget(parent)
    , d_ptr(new StandardDocumentationViewPrivate)
{
    Q_D(StandardDocumentationView);

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);

    d->view = new QTextBrowser(this);
    d->view->setContextMenuPolicy(Qt::NoContextMenu);
    d->view->setOpenExternalLinks(false);
    d->baseFont = d->view->document()->defaultFont();
    d->view->viewport()->installEventFilter(this);
    mainLayout->addWidget(d->view);

    connect(d->view, &QTextBrowser::anchorClicked, this, [this](const QUrl& url) {
        Q_D(StandardDocumentationView);
        if (d->delegateLinks) {
            Q_EMIT linkClicked(url);
        }
    });

    findWidget->setEnabled(true);
    connect(findWidget, &DocumentationFindWidget::searchRequested, this, &StandardDocumentationView::search);
    connect(findWidget, &DocumentationFindWidget::searchDataChanged, this,
            &StandardDocumentationView::searchIncremental);
    connect(findWidget, &DocumentationFindWidget::searchFinished, this, &StandardDocumentationView::finishSearch);
}

StandardDocumentationView::~StandardDocumentationView() = default;

void StandardDocumentationView::search(const QString& text, DocumentationFindWidget::FindOptions options)
{
    Q_D(StandardDocumentationView);

    QTextDocument::FindFlags flags;
    if (options & DocumentationFindWidget::Previous) {
        flags |= QTextDocument::FindBackward;
    }
    if (options & DocumentationFindWidget::MatchCase) {
        flags |= QTextDocument::FindCaseSensitively;
    }
    d->view->find(text, flags);
}

void StandardDocumentationView::searchIncremental(const QString& text,
                                                  DocumentationFindWidget::FindOptions options)
{
    Q_D(StandardDocumentationView);

    QTextCursor cursor(d->view->document());
    cursor.movePosition(options & DocumentationFindWidget::Previous ? QTextCursor::End : QTextCursor::Start);
    d->view->setTextCursor(cursor);
    search(text, options);
}

void StandardDocumentationView::finishSearch()
{
    Q_D(StandardDocumentationView);

    auto cursor = d->view->textCursor();
    cursor.clearSelection();
    d->view->setTextCursor(cursor);
}

void StandardDocumentationView::initZoom(const QString& configSubGroup)
{
    Q_D(StandardDocumentationView);

    Q_ASSERT_X(!d->zoomController, "StandardDocumentationView::initZoom", "Can not initZoom a second time.");

    KConfigGroup outerGroup(KSharedConfig::openConfig(), QStringLiteral("Documentation View"));
    const KConfigGroup configGroup(&outerGroup, configSubGroup);
    d->zoomController = new ZoomController(configGroup, this);
    connect(d->zoomController, &ZoomController::factorChanged, this, &StandardDocumentationView::updateZoomFactor);
    updateZoomFactor(d->zoomController->factor());
}

void StandardDocumentationView::setDocumentation(const IDocumentation::Ptr& documentation)
{
    Q_D(StandardDocumentationView);

    if (d->documentation) {
        disconnect(d->documentation.data());
    }
    d->documentation = documentation;
    update();
    if (d->documentation) {
        connect(d->documentation.data(), &IDocumentation::descriptionChanged, this,
                &StandardDocumentationView::update);
    }
}

void StandardDocumentationView::update()
{
    Q_D(StandardDocumentationView);

    if (d->documentation) {
        setHtml(d->documentation->description());
    } else {
        qCDebug(DOCUMENTATION) << "calling StandardDocumentationView::update() on an uninitialized view";
    }
}

void StandardDocumentationView::setOverrideCssFile(const QString& cssFilePath)
{
    QFile file(cssFilePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qCWarning(DOCUMENTATION) << "cannot read CSS file" << cssFilePath << ':' << file.error()
                                 << file.errorString();
        return;
    }
    setOverrideCssCode(file.readAll());
}

void StandardDocumentationView::setOverrideCssCode(const QByteArray& cssCode)
{
    Q_D(StandardDocumentationView);

    d->view->document()->setDefaultStyleSheet(QString::fromUtf8(cssCode));
    if (d->documentation) {
        update();
    }
}

void StandardDocumentationView::load(const QUrl& url)
{
    Q_D(StandardDocumentationView);
    d->view->setSource(url);
}

void StandardDocumentationView::setHtml(const QString& html)
{
    Q_D(StandardDocumentationView);
    d->view->setHtml(html);
}

void StandardDocumentationView::installUrlSchemeHandler(const QByteArray& scheme,
                                                        QWebEngineUrlSchemeHandler* handler)
{
    Q_UNUSED(scheme)
    Q_UNUSED(handler)
    qCWarning(DOCUMENTATION) << "custom URL scheme handlers require the Qt WebEngine documentation backend";
}

void StandardDocumentationView::setDelegateLinks(bool delegate)
{
    Q_D(StandardDocumentationView);
    d->delegateLinks = delegate;
    d->view->setOpenLinks(!delegate);
}

QMenu* StandardDocumentationView::createStandardContextMenu()
{
    Q_D(StandardDocumentationView);
    return d->view->createStandardContextMenu();
}

bool StandardDocumentationView::eventFilter(QObject* object, QEvent* event)
{
    Q_D(StandardDocumentationView);

    if (event->type() == QEvent::Wheel) {
        auto* wheelEvent = static_cast<QWheelEvent*>(event);
        if (d->zoomController && d->zoomController->handleWheelEvent(wheelEvent)) {
            return true;
        }
    } else if (event->type() == QEvent::MouseButtonPress) {
        const auto button = static_cast<QMouseEvent*>(event)->button();
        if (button == Qt::ForwardButton) {
            Q_EMIT browseForward();
            event->accept();
            return true;
        }
        if (button == Qt::BackButton) {
            Q_EMIT browseBack();
            event->accept();
            return true;
        }
    }
    return QWidget::eventFilter(object, event);
}

void StandardDocumentationView::contextMenuEvent(QContextMenuEvent* event)
{
    auto* menu = createStandardContextMenu();
    if (!menu) {
        return;
    }
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->popup(event->globalPos());
}

void StandardDocumentationView::updateZoomFactor(double zoomFactor)
{
    Q_D(StandardDocumentationView);

    auto font = d->baseFont;
    if (font.pointSizeF() > 0) {
        font.setPointSizeF(font.pointSizeF() * zoomFactor);
    } else if (font.pixelSize() > 0) {
        font.setPixelSize(qRound(font.pixelSize() * zoomFactor));
    }
    d->view->document()->setDefaultFont(font);
}

void StandardDocumentationView::keyReleaseEvent(QKeyEvent* event)
{
    Q_D(StandardDocumentationView);

    if (d->zoomController && d->zoomController->handleKeyPressEvent(event)) {
        return;
    }
    QWidget::keyReleaseEvent(event);
}

#include "moc_standarddocumentationview.cpp"
