include("${CMAKE_SOURCE_DIR}/src/make/config.cmake")

if (WIN32)
	# Qt 6 runtime deployment. The Qt5-era code below used to list the DLLs by
	# hand (and relied on _qt5Core_install_prefix, which Qt 6 does not define),
	# so `cmake --install` failed. Let windeployqt decide instead: it also picks
	# up the modules that only the plugins use (Sql, PrintSupport, Multimedia),
	# which are not linked into the loader.
	if (TARGET Qt6::qmake)
		get_target_property(_qmake_executable Qt6::qmake IMPORTED_LOCATION)
		get_filename_component(_qt_bin_dir "${_qmake_executable}" DIRECTORY)
	endif ()
	find_program(WINDEPLOYQT_EXECUTABLE
		NAMES windeployqt
		HINTS "${_qt_bin_dir}")
	if (NOT WINDEPLOYQT_EXECUTABLE)
		message(FATAL_ERROR "windeployqt was not found; it is required to prepare the Qt runtime on Windows")
	endif ()

	install(CODE "
		file(TO_CMAKE_PATH \"\${CMAKE_INSTALL_PREFIX}\" _prefix)
		set(_app_dir \"\${_prefix}/${INSTALL_BINS}\")
		file(GLOB _plugin_dlls \"\${_prefix}/${INSTALL_PLUGINS}/*.dll\")
		message(STATUS \"Deploying the Qt runtime into \${_app_dir}\")
		execute_process(
			COMMAND \"${WINDEPLOYQT_EXECUTABLE}\" --dir \"\${_app_dir}\"
				\"\${_app_dir}/vacuum.exe\" \${_plugin_dlls}
			RESULT_VARIABLE _windeployqt_result
			OUTPUT_VARIABLE _windeployqt_output
			ERROR_VARIABLE _windeployqt_output)
		if (NOT _windeployqt_result EQUAL 0)
			message(FATAL_ERROR \"windeployqt failed: \${_windeployqt_output}\")
		endif ()
	" COMPONENT Runtime)
endif (WIN32)
