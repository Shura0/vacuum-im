#ifndef VPXLOADER_H
#define VPXLOADER_H

#include <QLibrary>
#include <QString>

//libvpx is loaded at runtime only (the plugin builds without libvpx-dev), so
//the library name has to follow the platform. The Linux soname changes with
//each release and Windows ships it as vpx.dll (vcpkg), not as a .so.
inline QLibrary *loadVpxLibrary(QObject *AParent)
{
#ifdef Q_OS_WIN
	const char *names[] = { "vpx.dll", "libvpx.dll" };
#elif defined(Q_OS_MACOS)
	const char *names[] = { "libvpx.dylib", "vpx.dylib" };
#else
	const char *names[] = { "libvpx.so.12", "libvpx.so.11", "libvpx.so.10", "libvpx.so" };
#endif
	for (const char *name : names)
	{
		QLibrary *lib = new QLibrary(QString::fromLatin1(name), AParent);
		if (lib->load())
			return lib;
		delete lib;
	}
	return nullptr;
}

#endif // VPXLOADER_H
