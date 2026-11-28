project(messagemarkup)

set(PLUGIN_NAME "messagemarkup")
set(PLUGIN_DISPLAY_NAME "Message Markup")
set(PLUGIN_DEPENDENCIES messageprocessor servicediscovery) # used only in CPack
# set(${PLUGIN_NAME}_IS_ESSENTIAL YES)   # only for plugins the client cannot start without

include("messagemarkup.cmake")
include("${CMAKE_SOURCE_DIR}/src/plugins/plugins.cmake")
