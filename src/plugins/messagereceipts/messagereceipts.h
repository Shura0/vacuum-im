#ifndef MESSAGERECEIPTS_H
#define MESSAGERECEIPTS_H

#include <QObject>
#include <QPointer>
#include <QSet>
#include <QHash>
#include <QDateTime>
#include <interfaces/ipluginmanager.h>
#include <interfaces/imessageprocessor.h>
#include <interfaces/imessagestylemanager.h>
#include <interfaces/imessagestore.h>
#include <definitions/messagedataroles.h>
#include <interfaces/istanzaprocessor.h>
#include <interfaces/iservicediscovery.h>
#include <interfaces/ixmppstreammanager.h>
#include <interfaces/imessagewidgets.h>
#include <interfaces/imessagedocumentcontext.h>
#include <utils/message.h>
#include <utils/stanza.h>

#define MESSAGERECEIPTS_UUID "{A4F4D311-4E5B-4E45-9DD8-9B4B4C81B0F3}"

class QTextBrowser;

// Kind of message the plugin acknowledges automatically (XEP-0184 §2.2.2):
// chat messages with a body and a stanza id, requested by the sender.
class MessageReceipts :
	public QObject,
	public IPlugin,
	public IMessageEditor,
	public IMessageStyleHandler
{
	Q_OBJECT;
	Q_INTERFACES(IPlugin IMessageEditor IMessageStyleHandler);
	Q_PLUGIN_METADATA(IID "org.vacuum-im.plugins.MessageReceipts");
public:
	MessageReceipts();
	~MessageReceipts();
	//IPlugin
	virtual QObject *instance() { return this; }
	virtual QUuid pluginUuid() const { return QUuid(MESSAGERECEIPTS_UUID); }
	virtual void pluginInfo(IPluginInfo *APluginInfo);
	virtual bool initConnections(IPluginManager *APluginManager, int &AInitOrder);
	virtual bool initObjects();
	virtual bool initSettings();
	virtual bool startPlugin() { return true; }
	//IMessageEditor
	virtual bool messageReadWrite(int AOrder, const Jid &AStreamJid, Message &AMessage, int ADirection);
	//IMessageStyleHandler
	virtual bool messageStyleContentInsert(int AOrder, QWidget *AWidget, const QString &AHtml, QString &AModifiedHtml, const IMessageStyleContentOptions &AOptions);
	virtual QString messageStyleContentSlot(int AOrder, QWidget *AWidget, const QString &ASlotName, bool ASlotInTemplate, const IMessageStyleContentOptions &AOptions);
signals:
	//Message Delivery Receipts
	void messageReceiptRequested(const Jid &AStreamJid, const Message &AMessage);
	void messageReceiptReceived(const Jid &AStreamJid, const QString &AMessageId, const Jid &AContactJid);
protected:
	bool isOutgoingRequestable(const Jid &AStreamJid, const Message &AMessage) const;
	bool isReceiptRequest(const Jid &AStreamJid, const Message &AMessage) const;
	void sendMessageReceipt(const Jid &AStreamJid, const Message &AMessage) const;
	void showMessageReceipt(const Jid &AStreamJid, const QString &AMessageId, const Jid &AContactJid);
	bool isSupportedByContact(const Jid &AStreamJid, const Jid &AContactJid) const;
	void applyReceiptMark(QTextBrowser *ABrowser, const QString &AMessageId, bool ADelivered) const;
	// Resolves this message's visible check glyph once and registers it as a
	// live anchor; later patches use the anchor instead of searching the text.
	bool ensureReceiptAnchor(QTextBrowser *ABrowser, const QString &AMessageId, bool ADelivered) const;
private:
	IPluginManager *FPluginManager;
	IStanzaProcessor *FStanzaProcessor;
	IServiceDiscovery *FDiscovery;
	IMessageProcessor *FMessageProcessor;
	IMessageWidgets *FMessageWidgets;
	IMessageDocumentContextManager *FMessageContextManager;
	IMessageStore *FMessageStore;
private:
	// The document context of each rendered message whose mark carries a
	// locator. The cursor follows the message through edits and lets a later
	// receipt patch search inside this message instead of the whole document.
	QHash<QString, MessageDocumentContext> FMarkContexts;
	mutable QSet<QString> FRequestedDisco;
};

#endif // MESSAGERECEIPTS_H