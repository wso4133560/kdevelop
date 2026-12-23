add_definitions(-DTRANSLATION_DOMAIN=\"kdevthucompiler\")

set(kdevthucompiler_SRCS
    thucompilerplugin.cpp
    thucompilerutils.cpp
    thucompilerutils.h
)

if(BUILD_TESTING)
    ecm_add_test(test_thucompiler.cpp thucompilerutils.cpp TEST_NAME test_thucompiler LINK_LIBRARIES Qt::Test)
endif()

kdevplatform_add_plugin(kdevthucompiler SOURCES ${kdevthucompiler_SRCS})
target_link_libraries(kdevthucompiler
    KDev::Interfaces
    KDev::Util
    KF6::ConfigCore
    KF6::I18n
    Qt::Widgets
)
