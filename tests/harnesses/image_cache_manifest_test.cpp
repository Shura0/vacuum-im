// Offscreen check of the image cache fast path used by the per-message view:
// preview lookup reads only headers (never the full original), and repeated
// touches coalesce into a single deferred manifest write.
#include <QApplication>
#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>
#include <QEventLoop>
#include <QTemporaryDir>
#include <cstdio>

#include "cachemanager.h"
#include <definitions/optionvalues.h>
#include <utils/options.h>

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

int main(int argc, char **argv)
{
	QApplication app(argc,argv);
	Options::setDefaultValue(OPV_MESSAGES_IMAGES_MAXDOWNLOADMB, IV_DEFAULT_MAX_DOWNLOAD_MB);
	Options::setDefaultValue(OPV_MESSAGES_IMAGES_MAXDIMENSION, IV_DEFAULT_MAX_DIMENSION);
	Options::setDefaultValue(OPV_MESSAGES_IMAGES_PREVIEWDIMENSION, IV_DEFAULT_PREVIEW_DIMENSION);
	Options::setDefaultValue(OPV_MESSAGES_IMAGES_CACHE_MAXBYTES, IV_DEFAULT_CACHE_MAX_BYTES);
	Options::setDefaultValue(OPV_MESSAGES_IMAGES_CACHE_MAXAGE_DAYS, IV_DEFAULT_CACHE_MAX_AGE_DAYS);
	Options::setDefaultValue(OPV_MESSAGES_IMAGES_CACHE_MAXCOUNT, IV_DEFAULT_CACHE_MAX_COUNT);

	QTemporaryDir temp;
	CHECK(temp.isValid(),"temporary cache root created");
	CacheManager cache;
	CHECK(cache.init(temp.path()),"cache initialized");

	QImage image(640,480,QImage::Format_RGB32);
	image.fill(Qt::blue);
	QByteArray png;
	{
		QBuffer buffer(&png);
		buffer.open(QIODevice::WriteOnly);
		image.save(&buffer,"PNG");
	}
	const QUrl url(QLatin1String("https://example.org/picture.png"));
	const QString cachePath = cache.filePath(url);
	const CacheManager::PreviewResult preview =
		CacheManager::makePreviewData(png,cache.maxDimension(),cache.maxDownloadBytes(),cache.previewDimension());
	CHECK(preview.valid,"preview generated");
	QString previewPath;
	CHECK(cache.applyPreview(cachePath,png,preview.previewPng,previewPath),"image and preview stored");

	qint64 imageBytes = 0;
	qint64 previewBytes = 0;
	const QString found = cache.cachedPreviewPath(cachePath,&imageBytes,&previewBytes);
	CHECK(found==previewPath,"cached preview found by cache path");
	CHECK(imageBytes==png.size() && previewBytes==QFileInfo(previewPath).size(),"cached sizes reported");
	CHECK(cache.cachedPreviewPath(cache.previewFilePath(cachePath)).isEmpty(),"preview is not mistaken for an original");

	// An image smaller than the preview limit is stored at its original size;
	// its preview must be reused instead of being regenerated forever.
	QImage smallImage(200,150,QImage::Format_RGB32);
	smallImage.fill(Qt::green);
	QByteArray smallPng;
	{
		QBuffer buffer(&smallPng);
		buffer.open(QIODevice::WriteOnly);
		smallImage.save(&buffer,"PNG");
	}
	const QString smallPath = cache.filePath(QUrl(QLatin1String("https://example.org/small.png")));
	const CacheManager::PreviewResult smallPreview =
		CacheManager::makePreviewData(smallPng,cache.maxDimension(),cache.maxDownloadBytes(),cache.previewDimension());
	CHECK(smallPreview.valid,"small image preview generated");
	QString smallPreviewPath, smallReused;
	CHECK(cache.applyPreview(smallPath,smallPng,smallPreview.previewPng,smallPreviewPath),"small image and preview stored");
	CHECK(!smallPreviewPath.isEmpty(),"small preview path reported");
	CHECK(cache.cachedPreviewPath(smallPath)==smallPreviewPath,"small image preview reused without upscaling");
	CHECK(cache.reusePreview(smallPath,smallPng,smallReused) && smallReused==smallPreviewPath,
		"reusePreview accepts non-upscaled small preview");

	// Repeated touches must not rewrite index.json until the coalescing timer fires.
	const QString manifestPath = QDir(cache.dir()).filePath(IV_MANIFEST_FILENAME);
	CHECK(QFile::remove(manifestPath),"manifest removed to observe deferred save");
	for (int i=0; i<200; ++i)
	{
		cache.touch(cachePath,imageBytes);
		cache.touch(previewPath,previewBytes);
		cache.scheduleManifestSave();
	}
	CHECK(!QFileInfo::exists(manifestPath),"200 scheduled touches did not write the manifest synchronously");
	QEventLoop loop;
	QTimer::singleShot(1000,&loop,&QEventLoop::quit);
	loop.exec();
	CHECK(QFileInfo::exists(manifestPath),"coalesced manifest written after the event loop runs");

	QFile mfile(manifestPath);
	const bool manifestReadable = mfile.open(QIODevice::ReadOnly);
	CHECK(manifestReadable,"manifest readable");
	const QJsonDocument doc = manifestReadable ? QJsonDocument::fromJson(mfile.readAll()) : QJsonDocument();
	mfile.close();
	const QJsonArray files = doc.object().value(QLatin1String("files")).toArray();
	CHECK(files.size()==4,"manifest contains both images with their previews");

	// A continuous stream of touches must still persist periodically.
	CHECK(QFile::remove(manifestPath),"manifest removed to observe throttled save");
	int ticks = 0;
	QEventLoop throttleLoop;
	QTimer ticker;
	QObject::connect(&ticker,&QTimer::timeout,&throttleLoop,[&]()
	{
		cache.touch(cachePath,imageBytes);
		cache.touch(previewPath,previewBytes);
		cache.scheduleManifestSave();
		if (QFileInfo::exists(manifestPath) || ++ticks>=15)
			throttleLoop.quit();
	});
	ticker.start(100);
	throttleLoop.exec();
	CHECK(QFileInfo::exists(manifestPath),"continuous touches still produce a periodic manifest write");

	// A preview made with another dimension limit must not be reused.
	QImage other(100,100,QImage::Format_RGB32);
	other.fill(Qt::red);
	CHECK(other.save(previewPath,"PNG"),"mismatched preview written");
	CHECK(cache.cachedPreviewPath(cachePath).isEmpty(),"preview with mismatched size rejected");

	return failed;
}
