#include "jid.h"

#include <QReadWriteLock>

#ifdef USE_SYSTEM_IDN
#	include <stringprep.h>
#else
#	include <thirdparty/idn/stringprep.h>
#endif

static const QChar CharDog = '@';
static const QChar CharSlash = '/';
static const QList<QChar> EscChars =     QList<QChar>()   << QChar(0x5c) << QChar(0x20) << QChar(0x22) << QChar(0x26) << QChar(0x27) << QChar(0x2f) << QChar(0x3a) << QChar(0x3c) << QChar(0x3e) << QChar(0x40);
static const QList<QString> EscStrings = QList<QString>() <<"\\5c"<<"\\20"<<"\\22"<<"\\26"<<"\\27"<<"\\2f"<<"\\3a"<<"\\3c"<<"\\3e"<<"\\40";

QHash<QString,Jid> Jid::FJidCache;
const Jid Jid::null;

static bool JidStreamOperatorsRegistered = false;
inline void registerJidStreamOperators()
{
	if (!JidStreamOperatorsRegistered)
	{
		JidStreamOperatorsRegistered = true;
		qRegisterMetaType<Jid>("Jid");
	}
}

// The Jid cache is a process wide table: the file message archive database
// synchronizer parses the jids of the archived streams in its own thread while
// the main thread parses the jids of the incoming stanzas.  An unsynchronized
// insert rehashes the buckets under a concurrent reader, and the reader then
// copies a Jid whose data pointer is already freed.
//
// The lock is intentionally never destroyed: the statics of the library are
// torn down before the last worker thread stops at the application exit.
static QReadWriteLock &jidCacheLock()
{
	static QReadWriteLock *lock = new QReadWriteLock();
	return *lock;
}

QString stringPrepare(const Stringprep_profile *AProfile, const QString &AString)
{
	QByteArray buffer = AString.toUtf8();
	if (!buffer.isEmpty() && buffer.size()<1024)
	{
		buffer.reserve(1024);
		if (stringprep(buffer.data(),buffer.capacity(),(Stringprep_profile_flags)0, AProfile) == STRINGPREP_OK)
			return QString::fromUtf8(buffer.constData());
	}
	return QString();
}

JidData::JidData()
{
	FNodeValid = true;
	FDomainValid = false;
	FResourceValid = true;
}

JidData::JidData(const JidData &AOther) : QSharedData(AOther)
{
	FFull = AOther.FFull;
	FPrepFull = AOther.FPrepFull;

	FBare = AOther.FBare;
	FPrepBare = AOther.FPrepBare;

	FNode = AOther.FNode;
	FPrepNode = AOther.FPrepNode;

	FDomain = AOther.FDomain;
	FPrepDomain = AOther.FPrepDomain;

	FResource = AOther.FResource;
	FPrepResource = AOther.FPrepResource;

	FNodeValid = AOther.FNodeValid;
	FDomainValid = AOther.FDomainValid;
	FResourceValid = AOther.FResourceValid;
}

Jid::Jid(const char *AJidStr)
{
	d = NULL;
	parseFromString(AJidStr);
	registerJidStreamOperators();
}

Jid::Jid(const QString &AJidStr)
{
	d = NULL;
	parseFromString(AJidStr);
	registerJidStreamOperators();
}

Jid::Jid(const QString &ANode, const QString &ADomain, const QString &AResource)
{
	d = NULL;
	parseFromString(ANode+CharDog+ADomain+CharSlash+AResource);
	registerJidStreamOperators();
}

Jid::~Jid()
{

}

bool Jid::isValid() const
{
	return d->FDomainValid && d->FNodeValid && d->FResourceValid && d->FFull.size()<1023;
}

bool Jid::isEmpty() const
{
	return d->FNode.isEmpty() && d->FDomain.isEmpty() && d->FResource.isEmpty();
}

bool Jid::hasNode() const
{
	return !d->FNode.isEmpty();
}

QString Jid::node() const
{
	return d->FNode;
}

QString Jid::pNode() const
{
	return d->FPrepNode;
}

QString Jid::uNode() const
{
	return unescape(d->FNode);
}

void Jid::setNode(const QString &ANode)
{
	parseFromString(ANode+CharDog+domain()+CharSlash+resource());
}

bool Jid::hasDomain() const
{
	return !d->FDomain.isEmpty();
}

QString Jid::domain() const
{
	return d->FDomain;
}

QString Jid::pDomain() const
{
	return d->FPrepDomain;
}

void Jid::setDomain(const QString &ADomain)
{
	parseFromString(node()+CharDog+ADomain+CharSlash+resource());
}

bool Jid::hasResource() const
{
	return !d->FResource.isEmpty();
}

QString Jid::resource() const
{
	return d->FResource;
}

QString Jid::pResource() const
{
	return d->FPrepResource;
}

void Jid::setResource(const QString &AResource)
{
	parseFromString(node()+CharDog+domain()+CharSlash+AResource);
}

QString Jid::bare() const
{
	return d->FBare;
}

QString Jid::pBare() const
{
	return d->FPrepBare;
}

QString Jid::uBare() const
{
	QString ubare;
	if (!d->FNode.isEmpty())
	{
		ubare += unescape(d->FNode);
		ubare += CharDog;
	}
	ubare += d->FDomain;
	return ubare;
}

QString Jid::full() const
{
	return d->FFull;
}

QString Jid::pFull() const
{
	return d->FPrepFull;
}

QString Jid::uFull() const
{
	QString ufull = uBare();
	if (!d->FResource.isEmpty())
	{
		ufull += CharSlash;
		ufull += d->FResource;
	}
	return ufull;
}

bool Jid::isBareEqual(const Jid &AJid) const
{
	return (d->FPrepBare == AJid.d->FPrepBare);
}

Jid &Jid::operator=(const QString &AJidStr)
{
	return parseFromString(AJidStr);
}

bool Jid::operator==(const Jid &AJid) const
{
	return (d->FPrepFull == AJid.d->FPrepFull);
}

bool Jid::operator==(const QString &AJidStr) const
{
	return (d->FPrepFull == Jid(AJidStr).d->FPrepFull);
}

bool Jid::operator!=(const Jid &AJid) const
{
	return !operator==(AJid);
}

bool Jid::operator!=(const QString &AJidStr) const
{
	return !operator==(AJidStr);
}

bool Jid::operator<(const Jid &AJid) const
{
	return (d->FPrepFull < AJid.d->FPrepFull);
}

bool Jid::operator>(const Jid &AJid) const
{
	return (d->FPrepFull > AJid.d->FPrepFull);
}

Jid Jid::fromUserInput(const QString &AJidStr)
{
	QString jidStr = AJidStr.trimmed();
	if (!jidStr.isEmpty())
	{
		int at = jidStr.indexOf(CharDog);
		int slash = jidStr.lastIndexOf(CharSlash);
		if (slash==-1 || slash<at)
			slash = jidStr.size();
		at = jidStr.lastIndexOf(CharDog, slash-jidStr.size()-1);
		return at>0 ? Jid(escape(unescape(jidStr.left(at))) + jidStr.right(jidStr.size()-at)) : Jid(jidStr);
	}
	return Jid::null;
}

QString Jid::escape(const QString &AUserNode)
{
	QString escNode;
	if (!AUserNode.isEmpty())
	{
		escNode.reserve(AUserNode.length()*3);

		for (int i=0; i<AUserNode.length(); i++)
		{
			int index = EscChars.indexOf(AUserNode.at(i));
			if (index==0 && EscStrings.indexOf(AUserNode.mid(i,3))>=0)
				escNode.append(EscStrings.at(index));
			else if (index > 0)
				escNode.append(EscStrings.at(index));
			else
				escNode.append(AUserNode.at(i));
		}
		
		escNode.squeeze();
	}
	return escNode;
}

QString Jid::unescape(const QString &AEscNode)
{
	QString nodeStr;
	if (!AEscNode.isEmpty())
	{
		nodeStr.reserve(AEscNode.length());

		int index;
		for (int i=0; i<AEscNode.length(); i++)
		{
			if (AEscNode.at(i)=='\\' && (index = EscStrings.indexOf(AEscNode.mid(i,3)))>=0)
			{
				nodeStr.append(EscChars.at(index));
				i += 2;
			}
			else
			{
				nodeStr.append(AEscNode.at(i));
			}
		}

		nodeStr.squeeze();
	}
	return nodeStr;
}

QString Jid::encode(const QString &AJidStr)
{
	QString encJid;
	if (!AJidStr.isEmpty())
	{
		encJid.reserve(AJidStr.length()*3);

		for (int i = 0; i < AJidStr.length(); i++)
		{
			if (AJidStr.at(i) == '@')
			{
				encJid.append("_at_");
			}
			else if (AJidStr.at(i) == '.')
			{
				encJid.append('.');
			}
			else if (!AJidStr.at(i).isLetterOrNumber())
			{
				QString hex = QString::asprintf("%%%02X", (unsigned int)(unsigned char)AJidStr.at(i).toLatin1());
				encJid.append(hex);
			}
			else
			{
				encJid.append(AJidStr.at(i));
			}
		}

		encJid.squeeze();
	}
	return encJid;
}

QString Jid::decode(const QString &AEncJid)
{
	QString jidStr;
	if (!AEncJid.isEmpty())
	{
		jidStr.reserve(AEncJid.length());

		for (int i = 0; i < AEncJid.length(); i++)
		{
			if (AEncJid.at(i) == '%' && (AEncJid.length()-i-1) >= 2)
			{
				jidStr.append(char(AEncJid.mid(i+1,2).toInt(NULL,16)));
				i += 2;
			}
			else
			{
				jidStr.append(AEncJid.at(i));
			}
		}

		for (int i = jidStr.length(); i >= 0; i--)
		{
			if (jidStr.mid(i, 4) == "_at_")
			{
				jidStr.replace(i, 4, "@");
				break;
			}
		}

		jidStr.squeeze();
	}
	return jidStr;
}

QString Jid::nodePrepare(const QString &ANode)
{
	return stringPrepare(stringprep_xmpp_nodeprep, ANode);
}

QString Jid::domainPrepare(const QString &ADomain)
{
	return stringPrepare(stringprep_nameprep, ADomain);
}

QString Jid::resourcePrepare(const QString &AResource)
{
	return stringPrepare(stringprep_xmpp_resourceprep, AResource);
}

Jid &Jid::parseFromString(const QString &AJidStr)
{
	bool isCached;
	{
		QReadLocker locker(&jidCacheLock());
		isCached = FJidCache.contains(AJidStr);
	}

	if (!isCached)
	{
		if (!d)
			d = new JidData;
		JidData *dd = d.data();

		if (!AJidStr.isEmpty())
		{
			int slash = AJidStr.indexOf(CharSlash);
			if (slash == -1)
				slash = AJidStr.size();
			int at = AJidStr.lastIndexOf(CharDog, slash-AJidStr.size()-1);

			// Build normal JID
			dd->FFull = QString();

			if (at > 0)
			{
				dd->FFull += AJidStr.left(at);
				dd->FNode = dd->FFull;
				dd->FFull.append(CharDog);
			}
			else
			{
				dd->FNode = QString();
			}

			if (slash-at-1 > 0)
			{
				int nodeSize = dd->FFull.size();
				dd->FFull += AJidStr.mid(at+1,slash-at-1);
				dd->FDomain = dd->FFull.mid(nodeSize);
			}
			else
			{
				dd->FDomain = QString();
			}

			if (!dd->FFull.isEmpty())
			{
				dd->FBare = dd->FFull;
			}
			else
			{
				dd->FBare = QString();
			}

			if (slash<AJidStr.size()-1)
			{
				dd->FFull.append(CharSlash);
				int bareSize = dd->FFull.size();
				dd->FFull += AJidStr.right(AJidStr.size()-slash-1);
				dd->FResource = dd->FFull.mid(bareSize);
			}
			else
			{
				dd->FResource = QString();
			}

			//Build prepared JID
			dd->FPrepFull = QString();

			if (!dd->FNode.isEmpty())
			{
				QString prepNode = nodePrepare(dd->FNode);
				if (!prepNode.isEmpty())
				{
					dd->FPrepFull += prepNode;
					dd->FNodeValid = !prepNode.startsWith("\\20") && !prepNode.endsWith("\\20");
				}
				else
				{
					dd->FPrepFull += dd->FNode;
					dd->FNodeValid = false;
				}
				dd->FPrepNode = dd->FPrepFull;
				dd->FPrepFull.append(CharDog);
			}
			else
			{
				dd->FPrepNode = QString();
				dd->FNodeValid = true;
			}

			if (!dd->FDomain.isEmpty())
			{
				int nodeSize = dd->FPrepFull.size();
				QString prepDomain = domainPrepare(dd->FDomain);
				if (!prepDomain.isEmpty())
				{
					dd->FPrepFull += prepDomain;
					dd->FDomainValid = true;
				}
				else
				{
					dd->FPrepFull += dd->FDomain;
					dd->FDomainValid = false;
				}
				dd->FPrepDomain = dd->FPrepFull.mid(nodeSize);
			}
			else
			{
				dd->FPrepDomain = QString();
				dd->FDomainValid = false;
			}

			if (!dd->FPrepFull.isEmpty())
			{
				dd->FPrepBare = dd->FPrepFull;
			}
			else
			{
				dd->FPrepBare = QString();
			}

			if (!dd->FResource.isEmpty())
			{
				dd->FPrepFull.append(CharSlash);
				int bareSize = dd->FPrepFull.size();
				QString prepResource = resourcePrepare(dd->FResource);
				if (!prepResource.isEmpty())
				{
					dd->FPrepFull += prepResource;
					dd->FResourceValid = true;
				}
				else
				{
					dd->FPrepFull += dd->FResource;
					dd->FResourceValid = false;
				}
				dd->FPrepResource = dd->FPrepFull.mid(bareSize);
			}
			else
			{
				dd->FPrepResource = QString();
				dd->FResourceValid = true;
			}
		}
		else
		{
			dd->FFull = dd->FPrepFull = QString();
			dd->FBare = dd->FPrepBare = QString();
			dd->FNode = dd->FPrepNode = QString();
			dd->FDomain = dd->FPrepDomain = QString();
			dd->FResource = dd->FPrepResource = QString();
			dd->FNodeValid = dd->FDomainValid = dd->FResourceValid = false;
		}
		// The jid may have been parsed by another thread while the lock was
		// released: the cached copy wins, so the table keeps one entry per
		// string whatever thread asked for it first.
		QWriteLocker locker(&jidCacheLock());
		if (FJidCache.contains(AJidStr))
			*this = FJidCache.value(AJidStr);
		else
			FJidCache.insert(AJidStr,*this);
	}
	else
	{
		QReadLocker locker(&jidCacheLock());
		*this = FJidCache.value(AJidStr);
	}
	return *this;
}

uint qHash(const Jid &AKey)
{
	return qHash(AKey.pFull());
}

QDataStream &operator<<(QDataStream &AStream, const Jid &AJid)
{
	AStream << AJid.full();
	return AStream;
}

QDataStream &operator>>(QDataStream &AStream, Jid &AJid)
{
	QString jid;
	AStream >> jid;
	AJid = jid;
	return AStream;
}
