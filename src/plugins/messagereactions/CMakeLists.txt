project(messagereactions)

set(PLUGIN_NAME "messagereactions")
set(PLUGIN_DISPLAY_NAME "Message Reactions")
set(PLUGIN_DEPENDENCIES messageprocessor stanzaprocessor messagewidgets optionsmanager servicediscovery multiuserchat) # used only in CPack

include("messagereactions.cmake")
include("${CMAKE_SOURCE_DIR}/src/plugins/plugins.cmake")
