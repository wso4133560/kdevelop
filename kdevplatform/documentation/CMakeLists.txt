add_definitions(-DTRANSLATION_DOMAIN=\"kdevplatform\")

if(KDEV_ENABLE_WEBENGINE)
    find_package(Qt6WebEngineWidgets CONFIG)
    set_package_properties(Qt6WebEngineWidgets PROPERTIES
        PURPOSE "QtWebEngine, for integrated documentation"
        URL "https://qt.io/"
        TYPE REQUIRED)
    set(standarddocumentationview_source standarddocumentationview.cpp)
else()
    set(standarddocumentationview_source standarddocumentationview_qtextbrowser.cpp)
endif()

set(KDevPlatformDocumentation_LIB_SRCS
    ${standarddocumentationview_source}
    documentationfindwidget.cpp
    documentationview.cpp
)

declare_qt_logging_category(KDevPlatformDocumentation_LIB_SRCS
    TYPE LIBRARY
    CATEGORY_BASENAME "documentation"
)

ki18n_wrap_ui(KDevPlatformDocumentation_LIB_SRCS documentationfindwidget.ui)
kdevplatform_add_library(KDevPlatformDocumentation SOURCES ${KDevPlatformDocumentation_LIB_SRCS})

target_link_libraries(KDevPlatformDocumentation
PUBLIC
    KDev::Interfaces
PRIVATE
    KDev::Util
)

if(KDEV_ENABLE_WEBENGINE)
    target_link_libraries(KDevPlatformDocumentation PRIVATE Qt::WebEngineWidgets)
endif()

install(FILES
    documentationfindwidget.h
    standarddocumentationview.h
    DESTINATION ${KDE_INSTALL_INCLUDEDIR}/kdevplatform/documentation COMPONENT Devel
 )
