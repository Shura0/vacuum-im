#ifndef STYLEVIEWER_H
#define STYLEVIEWER_H

#include <QTextBrowser>
#include <QObject>
#include <utils/animatedtextbrowser.h>

class IMessageDocumentContextManager;

class StyleViewer:
	public AnimatedTextBrowser
{
	Q_OBJECT;
public:
	StyleViewer(QWidget *AParent);
	~StyleViewer();
	QSize sizeHint() const;
	QSize minimumSizeHint() const;
	// The manager resolves the [start,end) ranges of the copyable message
	// bodies of this viewer's document; the copy handler intersects the
	// selection with them. Owned by the MessageWidgets plugin.
	void setDocumentContextManager(IMessageDocumentContextManager *AManager);
protected:
	void mousePressEvent(QMouseEvent *AEvent) override;
	void keyPressEvent(QKeyEvent *AEvent) override;
	bool viewportEvent(QEvent *AEvent) override;
private:
	IMessageDocumentContextManager *FDocumentContextManager = nullptr;
};

#endif // STYLEVIEWER_H
