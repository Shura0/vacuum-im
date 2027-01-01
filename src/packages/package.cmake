if (WIN32)
	set(CPACK_GENERATOR NSIS)
	#set(CPACK_PACKAGE_EXECUTABLES ${VACUUM_LOADER_NAME} "Vacuum-IM")
	set(CPACK_NSIS_CREATE_ICONS_EXTRA "CreateShortCut '\$SMPROGRAMS\\\\$STARTMENU_FOLDER\\\\Vacuum-IM.lnk' '\$INSTDIR\\\\vacuum.exe'")
	set(CPACK_NSIS_CONTACT "http://www.vacuum-im.org")
	set(CPACK_PACKAGE_INSTALL_REGISTRY_KEY "VacuumIM")
endif (WIN32)

if (APPLE)
	set(CPACK_GENERATOR "DragNDrop")
	set(CPACK_DMG_FORMAT "UDBZ")
	set(CPACK_DMG_BACKGROUND_IMAGE "${CMAKE_SOURCE_DIR}/src/packages/macosx/background.png")
	set(CPACK_DMG_VOLUME_NAME "Vacuum-IM")
	set(CPACK_DMG_DS_STORE "${CMAKE_SOURCE_DIR}/src/packages/macosx/DS_Store")
	set(CPACK_PACKAGE_ICON "${CMAKE_SOURCE_DIR}/vacuum.icns")
endif (APPLE)

execute_process(COMMAND svnversion -n "${CMAKE_SOURCE_DIR}"
	OUTPUT_VARIABLE SVNREVISION)

set(CPACK_PACKAGE_NAME "Vacuum-IM")
set(VER_MAJOR 1)
set(VER_MINOR 5)
set(VER_PATCH 0)
set(VERSION "${VER_MAJOR}.${VER_MINOR}.${VER_PATCH}")

# Release packaging: CI passes the pushed v* tag as this variable so that the
# published .deb carries the tag version instead of the development default
# above (e.g. -DVACUUM_RELEASE_VERSION=1.4.0-beta). Non-tag builds leave it
# empty and keep packaging VERSION.
set(VACUUM_RELEASE_VERSION "" CACHE STRING "Package version taken from a release tag")
if (VACUUM_RELEASE_VERSION)
	string(REGEX REPLACE "^v" "" VACUUM_RELEASE_VERSION "${VACUUM_RELEASE_VERSION}")
	# Debian reads "-" as the separator before the packaging revision, so the
	# tag's prerelease marker becomes the canonical "~beta" form, which also
	# sorts before the final release in dpkg's version comparison.
	string(REGEX REPLACE "[-+]" "~" VACUUM_RELEASE_VERSION "${VACUUM_RELEASE_VERSION}")
	string(REGEX MATCH "^([0-9]+)\\.([0-9]+)\\.([0-9]+)(~[A-Za-z0-9.~]*)?$" _verMatch "${VACUUM_RELEASE_VERSION}")
	if (NOT _verMatch)
		message(FATAL_ERROR "VACUUM_RELEASE_VERSION '${VACUUM_RELEASE_VERSION}' is not a <major>.<minor>.<patch>[-prerelease] tag version")
	endif (NOT _verMatch)
	set(VER_MAJOR "${CMAKE_MATCH_1}")
	set(VER_MINOR "${CMAKE_MATCH_2}")
	set(VER_PATCH "${CMAKE_MATCH_3}")
	set(VERSION "${VACUUM_RELEASE_VERSION}")
endif (VACUUM_RELEASE_VERSION)

# A tag is authoritative: never decorate its version with the legacy -r<svn>
# revision, whose "-" would also break Debian's version parsing.
if (NOT VACUUM_RELEASE_VERSION AND NOT (SVNREVISION STREQUAL "" OR SVNREVISION STREQUAL "Unversioned directory"))
	set(VERSION "${VERSION}-r${SVNREVISION}")
endif (NOT VACUUM_RELEASE_VERSION AND NOT (SVNREVISION STREQUAL "" OR SVNREVISION STREQUAL "Unversioned directory"))

set(CPACK_PACKAGE_VERSION_MAJOR ${VER_MAJOR})
set(CPACK_PACKAGE_VERSION_MINOR ${VER_MINOR})
set(CPACK_PACKAGE_VERSION_PATCH ${VER_PATCH})
# The DEB generator builds its Version field (and DEB-DEFAULT file name) from
# CPACK_PACKAGE_VERSION, which otherwise falls back to <major>.<minor>.<patch>
# and would drop a tag's prerelease suffix (1.4.0~beta -> 1.4.0).
set(CPACK_PACKAGE_VERSION "${VERSION}")
set(CPACK_PACKAGE_VENDOR "http://vacuum-im.googlecode.com")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "Vacuum-IM")
set(CPACK_RESOURCE_FILE_README "${CMAKE_SOURCE_DIR}/README.md")
if (NOT APPLE)
	set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_SOURCE_DIR}/COPYING")
endif (NOT APPLE)
set(CPACK_RESOURCE_FILE_WELCOME "${CMAKE_SOURCE_DIR}/CHANGELOG")
set(CPACK_PACKAGE_FILE_NAME "vacuum-im-${VERSION}-installer")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Vacuum-IM XMPP instant messaging client")

if (UNIX AND NOT APPLE)
	# Debian/Ubuntu package. Configure with -DCMAKE_INSTALL_PREFIX=/usr and run
	# `cpack -G DEB` from the build directory.
	set(CPACK_GENERATOR "DEB")
	set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
	set(CPACK_DEBIAN_PACKAGE_NAME "vacuum-im")
	set(CPACK_DEBIAN_PACKAGE_SECTION "net")
	set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
	set(CPACK_DEBIAN_PACKAGE_MAINTAINER "Vacuum-IM <vacuum-im@users.noreply.github.com>")
	set(CPACK_DEBIAN_PACKAGE_HOMEPAGE "https://github.com/Vacuum-IM")
	# Qt plugins are loaded at runtime, so dpkg-shlibdeps cannot see them.
	set(CPACK_DEBIAN_PACKAGE_DEPENDS "qt6-qpa-plugins, libqt6sql6-sqlite, libopus0")
	set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "qt6-translations-l10n")
	set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
	set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
endif (UNIX AND NOT APPLE)

include(CPack)

cpack_add_component_group(core
	DISPLAY_NAME "Core components"
	DESCRIPTION "Loader and utils library")
cpack_add_component_group(essential_plugins
	DISPLAY_NAME "Essential plugins"
	DESCRIPTION "Minimal set of plugins required for basic messaging and presence functionality")
cpack_add_component_group(optional_plugins
	DISPLAY_NAME "Optional plugins"
	DESCRIPTION "Plugins that not required, but still useful")
cpack_add_component_group(translations
	DISPLAY_NAME "Translations"
	DESCRIPTION "Translations to various languages")
foreach(LANG ${LOCALIZED_LANGS})
	lang_display_name(LANG_NAME ${LANG})
	cpack_add_component_group(${LANG}_translation
		DISPLAY_NAME "${LANG_NAME} translation"
		DESCRIPTION "${LANG_NAME} translation"
		PARENT_GROUP translations)
endforeach(LANG)
