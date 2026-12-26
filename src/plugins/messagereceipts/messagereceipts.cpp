#include "messagereceipts.h"

#include <definitions/namespaces.h>
#include <definitions/messageeditororders.h>
#include <definitions/messagestylehandlerorders.h>
#include <definitions/messagemarks.h>
#include <utils/logger.h>
#include <utils/messageviewdocuments.h>
#include <utils/messagemarkgate.h>
#include <utils/options.h>
#include <QTextBrowser>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextCharFormat>
#include <QTextOption>
#include <QFontMetricsF>
#include <QColor>
#include <QFont>
#include <QTimer>

// XEP-0184 Message Delivery Receipts.
//
// Outgoing chat messages get <request xmlns='urn:xmpp:receipts'/> and the
// peer confirms the delivery with a <received/> message. Inbound messages
// with a request are answered right from the message editor hook, so the
// reply does not go through the whole processing pipeline again.
//
// Delivery state is displayed as a mark placed by the message style template
// through the %contentSlot:marks% slot: gray check while waiting, green when a
// confirmation arrives. The mark carries a per-message locator (invisible
// zero-width characters) so a receipt is bound to the exact message in the
// style document. The mark is right aligned by a tab stop which is applied by
// a deferred pass, after the content is inserted into the style document.

// The mark is drawn by the style engine from the store-owned receipt state;
// there is no hidden locator to locate or patch.
static QString receiptMarkHtml(const QString &AMessageId, bool ADelivered)
{
	Q_UNUSED(AMessageId);
	ushort glyph = ADelivered ? 0x2714 : 0x2713;
	const char *cssClass = ADelivered ? MSMC_MARK_DELIVERED : MSMC_MARK_PENDING;
	return QString("<span class=\"%1\">%2</span>").arg(cssClass).arg(QString(QChar(glyph)));
}

MessageReceipts::MessageReceipts()
{
	FPluginManager = NULL;
	FStanzaProcessor = NULL;
	FDiscovery = NULL;
	FMessageProcessor = NULL;
	FMessageWidgets = NULL;
	FMessageStore = NULL;
}

MessageReceipts::~MessageReceipts()
{
	if (FMessageProcessor)
		FMessageProcessor->removeMessageEditor(MEO_DEFAULT,this);
	if (FMessageWidgets)
		FMessageWidgets->removeStyleHandler(MSHO_MESSAGERECEIPTS,this);
}

void MessageReceipts::pluginInfo(IPluginInfo *APluginInfo)
{
	APluginInfo->name = tr("Message Receipts");
	APluginInfo->description = tr("Requests and sends message delivery receipts (XEP-0184)");
	APluginInfo->version = "1.0";
	APluginInfo->author = "Vacuum-IM";
	APluginInfo->homePage = "http://www.vacuum-im.org";
	APluginInfo->dependences.append(QUuid(XMPPSTREAMS_UUID));
	APluginInfo->dependences.append(QUuid(STANZAPROCESSOR_UUID));
	APluginInfo->dependences.append(QUuid(MESSAGEPROCESSOR_UUID));
	APluginInfo->dependences.append(QUuid(SERVICEDISCOVERY_UUID));
	APluginInfo->dependences.append(QUuid(MESSAGEWIDGETS_UUID));
}

bool MessageReceipts::initConnections(IPluginManager *APluginManager, int &AInitOrder)
{
	Q_UNUSED(AInitOrder);
	FPluginManager = APluginManager;

	IPlugin *plugin = APluginManager->pluginInterface("IMessageStore").value(0,NULL);
	if (plugin)
		FMessageStore = qobject_cast<IMessageStore *>(plugin->instance());

	plugin = APluginManager->pluginInterface("IStanzaProcessor").value(0,NULL);
	if (plugin)
	{
		FStanzaProcessor = qobject_cast<IStanzaProcessor *>(plugin->instance());
	}

	plugin = APluginManager->pluginInterface("IServiceDiscovery").value(0,NULL);
	if (plugin)
	{
		FDiscovery = qobject_cast<IServiceDiscovery *>(plugin->instance());
	}

	plugin = APluginManager->pluginInterface("IMessageProcessor").value(0,NULL);
	if (plugin)
	{
		FMessageProcessor = qobject_cast<IMessageProcessor *>(plugin->instance());
	}

	plugin = APluginManager->pluginInterface("IMessageWidgets").value(0,NULL);
	if (plugin)
	{
		FMessageWidgets = qobject_cast<IMessageWidgets *>(plugin->instance());
	}

	return FStanzaProcessor!=NULL && FMessageProcessor!=NULL && FMessageWidgets!=NULL;
}

bool MessageReceipts::initObjects()
{
	if (FMessageProcessor)
	{
		FMessageProcessor->insertMessageEditor(MEO_DEFAULT,this);
	}
	if (FMessageWidgets)
	{
		FMessageWidgets->insertStyleHandler(MSHO_MESSAGERECEIPTS,this);
	}
	return true;
}

bool MessageReceipts::initSettings()
{
	return true;
}

bool MessageReceipts::messageReadWrite(int AOrder, const Jid &AStreamJid, Message &AMessage, int ADirection)
{
	Q_UNUSED(AOrder);

	if (ADirection == IMessageProcessor::DirectionOut)
	{
		if (isOutgoingRequestable(AStreamJid,AMessage))
		{
			// A receipt is always for a stanza id, so one has to be present.
			// It is generated only when the id is empty, so the other
			// plugins which already queued their marks for this id (the chat
			// markers plugin does it before this editor) do not become
			// out of sync with the final id sent on the wire.
			if (AMessage.id().isEmpty())
				AMessage.setRandomId();
			AMessage.stanza().addElement("request",NS_MESSAGE_RECEIPTS);
			LOG_STRM_DEBUG(AStreamJid,QString("Message receipt requested, to=%1, id=%2").arg(AMessage.to(),AMessage.id()));
			emit messageReceiptRequested(AStreamJid,AMessage);
			// The live window reads the role; makeRecord also sees the
			// <request> element when the archiver stores the row.
			AMessage.setData(MDR_MESSAGE_RECEIPT_STATE,IMessageStore::ReceiptRequested);
		}
	}
	else
	{
		QDomElement receivedElem = AMessage.stanza().firstElement("received",NS_MESSAGE_RECEIPTS);
		if (!receivedElem.isNull())
		{
			QString messageId = receivedElem.attribute("id");
			LOG_STRM_DEBUG(AStreamJid,QString("Message receipt received, from=%1, id=%2").arg(AMessage.from(),messageId));
			emit messageReceiptReceived(AStreamJid,messageId,AMessage.fromJid());
			showMessageReceipt(AStreamJid,messageId,AMessage.fromJid());
		}
		else if (isReceiptRequest(AStreamJid,AMessage))
		{
			sendMessageReceipt(AStreamJid,AMessage);
		}
	}
	return false;
}

bool MessageReceipts::isOutgoingRequestable(const Jid &AStreamJid, const Message &AMessage) const
{
	// Only chat messages with visible content request a receipt (XEP-0184 §2.2.1).
	if (!isOneToOneMarkEligible(AStreamJid,AMessage,false))
		return false;

	// Receipt confirmations never carry a request again.
	if (!AMessage.stanza().firstElement("received",NS_MESSAGE_RECEIPTS).isNull())
		return false;

	if (!AMessage.stanza().firstElement("request",NS_MESSAGE_RECEIPTS).isNull())
		return false;

	// Do not bother the peers which are known not to support the feature.
	return isSupportedByContact(AStreamJid,AMessage.toJid());
}

bool MessageReceipts::isReceiptRequest(const Jid &AStreamJid, const Message &AMessage) const
{
	// Same content/carbon limits as for outgoing requests (XEP-0184 §8.2).
	if (!isOneToOneMarkEligible(AStreamJid,AMessage,true))
		return false;

	// Only messages which explicitly ask for a receipt are acknowledged.
	if (AMessage.stanza().firstElement("request",NS_MESSAGE_RECEIPTS).isNull())
		return false;

	// A receipt is only possible for a message with a stanza id.
	return !AMessage.id().isEmpty();
}

void MessageReceipts::sendMessageReceipt(const Jid &AStreamJid, const Message &AMessage) const
{
	if (FStanzaProcessor)
	{
		Stanza receipt(STANZA_KIND_MESSAGE);
		receipt.setUniqueId().setTo(AMessage.fromJid().full());
		receipt.addElement("received",NS_MESSAGE_RECEIPTS).setAttribute("id",AMessage.id());
		// Sent directly, so the receipt is not duplicated or displayed anywhere.
		if (FStanzaProcessor->sendStanzaOut(AStreamJid,receipt))
		{
			LOG_STRM_DEBUG(AStreamJid,QString("Message receipt sent, to=%1, id=%2").arg(AMessage.from(),AMessage.id()));
		}
		else
		{
			LOG_STRM_WARNING(AStreamJid,QString("Failed to send message receipt, to=%1, id=%2").arg(AMessage.from(),AMessage.id()));
		}
	}
}

void MessageReceipts::showMessageReceipt(const Jid &AStreamJid, const QString &AMessageId, const Jid &AContactJid)
{
	if (AMessageId.isEmpty())
		return;

	// The row is authoritative: the state is remembered even when no window is
	// open, and a later history render restores the green mark from the store.
	if (FMessageStore != NULL)
		FMessageStore->setMessageReceipt(AStreamJid,AContactJid,AMessageId,
			IMessageStore::ReceiptDelivered,QDateTime::currentDateTime());

	IMessageChatWindow *window = FMessageWidgets!=NULL ? FMessageWidgets->findChatWindow(AStreamJid,AContactJid,false) : NULL;
	if (window == NULL || window->viewWidget()==NULL)
	{
		LOG_STRM_INFO(AStreamJid,QString("Message receipt received with no chat window open, from=%1, id=%2").arg(AContactJid.full(),AMessageId));
		return;
	}

	IMessageViewDocumentProvider *provider =
		qobject_cast<IMessageViewDocumentProvider *>(window->viewWidget()->styleWidget());
	if (provider!=NULL)
		provider->updateMessageMarks(AMessageId,IMessageStore::ReceiptDelivered,-1);
}

bool MessageReceipts::messageStyleContentInsert(int AOrder, QWidget *AWidget, const QString &AHtml, QString &AModifiedHtml, const IMessageStyleContentOptions &AOptions)
{
	Q_UNUSED(AWidget); Q_UNUSED(AHtml); Q_UNUSED(AModifiedHtml); Q_UNUSED(AOptions);
	return AOrder == MSHO_MESSAGERECEIPTS;
}

QString MessageReceipts::messageStyleContentSlot(int AOrder, QWidget *AWidget, const QString &ASlotName, bool ASlotInTemplate, const IMessageStyleContentOptions &AOptions)
{
	if (AOrder != MSHO_MESSAGERECEIPTS || !ASlotInTemplate || ASlotName != MSM_CONTENT_SLOT_MARKS)
		return QString();

	if (AWidget == NULL
		|| AOptions.kind != IMessageStyleContentOptions::KindMessage
		|| AOptions.direction != IMessageStyleContentOptions::DirectionOut
		|| AOptions.messageId.isEmpty())
		return QString();

	if (AOptions.receiptState <= 0)
		return QString();

	const bool delivered = AOptions.receiptState==IMessageStore::ReceiptDelivered;
	return receiptMarkHtml(AOptions.messageId,delivered);
}


bool MessageReceipts::isSupportedByContact(const Jid &AStreamJid, const Jid &AContactJid) const
{
	if (FDiscovery && AContactJid.isValid())
	{
		IDiscoInfo info = FDiscovery->discoInfo(AStreamJid,AContactJid);
		if (!info.features.isEmpty())
			return info.features.contains(NS_MESSAGE_RECEIPTS);

		// The capabilities are not known yet: ask once and allow the first
		// message, the following ones will be limited by the disco info.
		QString key = AStreamJid.pBare()+"\n"+AContactJid.pBare();
		if (!FRequestedDisco.contains(key))
		{
			FRequestedDisco.insert(key);
			FDiscovery->requestDiscoInfo(AStreamJid,AContactJid);
		}
	}
	return true;
}

