#ifndef VPXLOADER_H
#define VPXLOADER_H

#include <cstring>

#include <QLibrary>

#ifdef Q_OS_WIN
//Upstream libvpx only supports shared builds on ELF, OS/2 and Darwin, so
//vcpkg installs a static vpx.lib on Windows. The plugin links it directly and
//resolves the symbols below instead of loading a DLL that does not exist.
extern "C" {
void vpx_codec_destroy(...);
void vpx_codec_vp8_dx(...);
void vpx_codec_vp8_cx(...);
void vpx_codec_dec_init_ver(...);
void vpx_codec_enc_config_default(...);
void vpx_codec_enc_init_ver(...);
void vpx_codec_enc_config_set(...);
void vpx_codec_decode(...);
void vpx_codec_get_frame(...);
void vpx_codec_encode(...);
void vpx_codec_get_cx_data(...);
void vpx_img_wrap(...);
void vpx_img_free(...);
}
#endif

//The decoder and the encoder share this wrapper: it loads libvpx by platform
//name on Unix, and points at the statically linked symbols on Windows.
class VpxLib
{
public:
	VpxLib() : FLib(nullptr) {}
	~VpxLib() { delete FLib; }

	bool load();
	QFunctionPointer resolve(const char *AName) const;
	void unload() { if (FLib) FLib->unload(); }

private:
	QLibrary *FLib; //unused on Windows: the symbols are linked into the plugin
};

inline bool VpxLib::load()
{
#ifdef Q_OS_WIN
	return true;
#elif defined(Q_OS_MACOS)
	static const char *names[] = { "libvpx.dylib", "vpx.dylib" };
#else
	static const char *names[] = { "libvpx.so.12", "libvpx.so.11", "libvpx.so.10", "libvpx.so" };
	for (const char *name : names)
	{
		FLib = new QLibrary(QString::fromLatin1(name));
		if (FLib->load())
			return true;
		delete FLib;
		FLib = nullptr;
	}
	return false;
#endif
}

inline QFunctionPointer VpxLib::resolve(const char *AName) const
{
#ifdef Q_OS_WIN
	if (std::strcmp(AName, "vpx_codec_destroy") == 0) return reinterpret_cast<QFunctionPointer>(&vpx_codec_destroy);
	if (std::strcmp(AName, "vpx_codec_vp8_dx") == 0) return reinterpret_cast<QFunctionPointer>(&vpx_codec_vp8_dx);
	if (std::strcmp(AName, "vpx_codec_vp8_cx") == 0) return reinterpret_cast<QFunctionPointer>(&vpx_codec_vp8_cx);
	if (std::strcmp(AName, "vpx_codec_dec_init_ver") == 0) return reinterpret_cast<QFunctionPointer>(&vpx_codec_dec_init_ver);
	if (std::strcmp(AName, "vpx_codec_enc_config_default") == 0) return reinterpret_cast<QFunctionPointer>(&vpx_codec_enc_config_default);
	if (std::strcmp(AName, "vpx_codec_enc_init_ver") == 0) return reinterpret_cast<QFunctionPointer>(&vpx_codec_enc_init_ver);
	if (std::strcmp(AName, "vpx_codec_enc_config_set") == 0) return reinterpret_cast<QFunctionPointer>(&vpx_codec_enc_config_set);
	if (std::strcmp(AName, "vpx_codec_decode") == 0) return reinterpret_cast<QFunctionPointer>(&vpx_codec_decode);
	if (std::strcmp(AName, "vpx_codec_get_frame") == 0) return reinterpret_cast<QFunctionPointer>(&vpx_codec_get_frame);
	if (std::strcmp(AName, "vpx_codec_encode") == 0) return reinterpret_cast<QFunctionPointer>(&vpx_codec_encode);
	if (std::strcmp(AName, "vpx_codec_get_cx_data") == 0) return reinterpret_cast<QFunctionPointer>(&vpx_codec_get_cx_data);
	if (std::strcmp(AName, "vpx_img_wrap") == 0) return reinterpret_cast<QFunctionPointer>(&vpx_img_wrap);
	if (std::strcmp(AName, "vpx_img_free") == 0) return reinterpret_cast<QFunctionPointer>(&vpx_img_free);
	return nullptr;
#else
	return FLib != nullptr ? FLib->resolve(AName) : nullptr;
#endif
}

#endif // VPXLOADER_H
