#include <QCoreApplication>
#include <algorithm>
#include <functional>
#include <cstdio>
#include "utils/message.h"
#include "definitions/messagedataroles.h"

static Message msg(int i)
{
	Message m;
	m.setId(QString("id-%1").arg(i));
	m.setBody(QString("body %1").arg(i));
	m.setDateTime(QDateTime::fromSecsSinceEpoch(1000));
	m.setData(MDR_MESSAGE_STORE_ROW_ID,5000+i);
	return m;
}

int main(int argc,char **argv)
{
	QCoreApplication app(argc,argv);
	QList<Message> list;
	for (int i=0;i<12;i++) list.append(msg(i));
	std::reverse(list.begin(),list.end());          // arrive in reverse order on purpose
	std::stable_sort(list.begin(),list.end(),std::less<Message>());
	bool ok=true;
	for (int i=0;i<list.count();i++)
		if (list.at(i).body()!=QString("body %1").arg(i)) ok=false;
	printf(ok ? "PASS  12 same-second messages sorted by arrival (row id)\n"
	          : "FAIL  12 same-second messages lost arrival order\n");
	return ok ? 0 : 1;
}
