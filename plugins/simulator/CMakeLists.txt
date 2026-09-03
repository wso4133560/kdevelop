add_definitions(-DTRANSLATION_DOMAIN="kdevgrepsimulator")

set(kdevgrepsimulator_SRCS
    grepsimulatorplugin.cpp
    simulatorprofilemodel.cpp
)

qt_add_resources(kdevgrepsimulator_SRCS simulator.qrc)
kdevplatform_add_plugin(kdevgrepsimulator SOURCES ${kdevgrepsimulator_SRCS})
target_link_libraries(kdevgrepsimulator
    KDev::Interfaces
    KDev::Util
    KF6::ConfigCore
    KF6::I18n
    KF6::XmlGui
    Qt::Widgets
)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
