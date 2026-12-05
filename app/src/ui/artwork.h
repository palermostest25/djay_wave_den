#pragma once
// Album covers, from the audio files themselves: read off the screen's thread and kept for the browser and the decks.

#include <QHash>
#include <QImage>
#include <QObject>
#include <QStringList>
#include <QThreadPool>

namespace wave {

class Artwork : public QObject {
    Q_OBJECT
public:
    static Artwork &instance();
    // The cover of the audio file at ``path``: null while it is being read (``ready`` follows) or if it has none.
    QImage get(const QString &path);
    // The cover embedded in the file, read now (any thread).
    static QImage read(const QString &path);

signals:
    void ready();

private:
    Artwork();
    QHash<QString, QImage> images_;
    QStringList order_;   // oldest first
    QThreadPool pool_;
};

}  // namespace wave
