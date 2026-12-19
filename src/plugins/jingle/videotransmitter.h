#ifndef VIDEOTRANSMITTER_H
#define VIDEOTRANSMITTER_H

#include <QByteArray>
#include <QImage>
#include <QObject>
#include <QSize>
#include "vpxloader.h"

class QCamera;
class QMediaCaptureSession;
class QVideoFrame;
class QVideoSink;

/*
 * VP8 video transmitter: captures frames from the default camera and encodes
 * them with libvpx loaded at runtime. The encoded bitstream is delivered as
 * one packet per frame; MediaEngine takes care of the VP8 RTP packetization.
 */
class VideoTransmitter :
	public QObject
{
	Q_OBJECT;
public:
	explicit VideoTransmitter(QObject *AParent = nullptr);
	virtual ~VideoTransmitter();

	bool initialize();
	void start();
	void stop();
	void startPlaceholder();
	void stopPlaceholder();
	bool isStreamingPlaceholder() const;
	bool isActive() const;
	static bool hasCamera();
	void submitFrame(const QImage &AImage);
	void setQualityMode(int AMode);
	void adaptToNetwork(int ALossPercent, double ARttMs);

signals:
	void encodedFrame(const QByteArray &AData, quint32 ADuration90k);
	void localFrame(const QImage &AFrame);

private slots:
	void onVideoFrame(const QVideoFrame &AFrame);
	void onPlaceholderTick();

private:
	bool encodeImage(const QImage &AImage);
	bool applyQuality(int ALevel, const QString &AReason);
	void stopCamera();
	QImage buildPlaceholder() const;

private:
	QCamera *FCamera;
	QMediaCaptureSession *FSession;
	QVideoSink *FSink;
	QTimer *FPlaceholderTimer;
	VpxLib *FLib;
	alignas(16) char FCtx[8192]; //vpx_codec_ctx_t
	alignas(16) char FCfg[1024];  //vpx_codec_enc_cfg_t
	bool FReady;
	bool FPlaceholderMode;
	bool FForceKeyframe;
	int FPlaceholderTicks;
	QSize FSize;
	qint64 FPts;         //encoder/RTP timeline in 90 kHz ticks, advanced by the real frame gap
	qint64 FLastEmitMs;  //wall-clock ms of the last emitted frame; 0 before the first
	qint64 FLastFrameMs;
	int FEncodedFrames;
	int FQualityMode;
	int FLevel;
	qint64 FGoodSince;  //start of the current good-network streak, ms epoch; 0 = none
	qint64 FBadSince;   //start of the current bad-network streak, ms epoch; 0 = none
};

#endif // VIDEOTRANSMITTER_H
