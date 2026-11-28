#ifndef MESSAGEMARKUP_H
#define MESSAGEMARKUP_H

#include <QObject>
#include <QPair>
#include <QVector>
#include <interfaces/ipluginmanager.h>
#include <interfaces/imessageprocessor.h>
#include <interfaces/iservicediscovery.h>

#define MESSAGEMARKUP_UUID "D0CC48D2-0654-4661-9190-8E09E4D1BB95"

// XEP-0428 Message Markup: the message text lives only in <body/>, while the
// styling is carried by the separate <markup xmlns='urn:xmpp:markup:0'> element
// with code point ranges of the body: inline <span/> (emphasis/strong/code/
// deleted), block level <bcode/>, <list/> with <li/> items and nested <bquote/>
// quotations. The markup is applied to the rendered message document by the
// message writer chain, before the writers which may change the document text
// (the markdown renderer, the emoticons).

class QDomElement;
class QTextDocument;

class MessageMarkup :
	public QObject,
	public IPlugin,
	public IMessageWriter
{
	Q_OBJECT;
	Q_INTERFACES(IPlugin IMessageWriter);
	Q_PLUGIN_METADATA(IID "org.vacuum-im.plugins.MessageMarkup");
public:
	MessageMarkup();
	~MessageMarkup();
	//IPlugin
	virtual QObject *instance() { return this; }
	virtual QUuid pluginUuid() const { return QUuid(MESSAGEMARKUP_UUID); }
	virtual void pluginInfo(IPluginInfo *APluginInfo);
	virtual bool initConnections(IPluginManager *APluginManager, int &AInitOrder);
	virtual bool initObjects();
	virtual bool initSettings() { return true; }
	virtual bool startPlugin() { return true; }
	//IMessageWriter
	virtual bool writeMessageHasText(int AOrder, Message &AMessage, const QString &ALang);
	virtual bool writeMessageToText(int AOrder, Message &AMessage, QTextDocument *ADocument, const QString &ALang);
	virtual bool writeTextToMessage(int AOrder, QTextDocument *ADocument, Message &AMessage, const QString &ALang);
protected:
	QDomElement findMarkup(const Message &AMessage, const QString &ALang) const;
	void applySpan(QTextDocument *ADocument, const QVector<int> &APositionMap, const QDomElement &ASpanElem) const;
	void applyCodeBlock(QTextDocument *ADocument, const QVector<int> &APositionMap, const QDomElement &ABcodeElem) const;
private:
	IMessageProcessor *FMessageProcessor;
	IServiceDiscovery *FDiscovery;
};

#endif // MESSAGEMARKUP_H
