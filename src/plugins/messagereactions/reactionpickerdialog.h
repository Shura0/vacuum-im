#ifndef REACTIONPICKERDIALOG_H
#define REACTIONPICKERDIALOG_H

#include <QDialog>
#include <QString>
#include <QStringList>

class ReactionPickerDialog :
	public QDialog
{
	Q_OBJECT;
public:
	explicit ReactionPickerDialog(QWidget *AParent = NULL);
	virtual QString selectedEmoji() const;
	static QString selectEmoji(QWidget *AParent);
	// The most common reactions first, one flat grid of ten columns.
	static QStringList emojiPalette();
protected slots:
	void onEmojiClicked();
private:
	QString FSelected;
};

#endif // REACTIONPICKERDIALOG_H
