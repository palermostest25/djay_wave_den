#include "ui/browser.h"

#include "ui/artwork.h"

#include "core/rekordbox.h"

#include "app/gig.h"
#include "core/clock.h"
#include "core/keys.h"
#include "ui/widgets.h"

#include <QAbstractListModel>
#include <QCollator>
#include <QDir>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScroller>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <algorithm>
#include <set>

namespace wave {

constexpr double kDoubleTap = .5;  // seconds between the two taps that open a playlist
const QColor kBlue(kAccent);

// djay's library as the browser last read it.
struct LibrarySnapshot {
    std::map<QString, DjayTrack> tracks;
    std::vector<DjayPlaylist> playlists;
    std::vector<DjayHistory> history;
    std::set<QString> repeated;   // djay's own entry of a stick's or the collection's track: listed once
    QString error, summary;
    QString sticks;   // stickSignature() when this was read
};

struct Category {
    QString id, name;
    int count = 0;
    bool folder = false;
    bool match = false;   // a key that mixes with the deck being mixed from
};

namespace {

QFont arial(double size, bool bold = false) {
    QFont f(QStringLiteral("Arial"));
    f.setPixelSize(std::max(9, int(std::lround(size))));
    f.setBold(bold);
    return f;
}

QString minutes(double seconds) {
    const int s = int(std::max(0.0, seconds));
    return QStringLiteral("%1:%2").arg(s / 60, 2, 10, QChar('0')).arg(s % 60, 2, 10, QChar('0'));
}

QString keyOf(const DjayTrack &t) { return keyText(djayKeyName(t.key)); }

// Drag to scroll with momentum, for a finger or a mouse alike. A press becomes a tap only if the finger
// stays put, so a scroll never opens or picks what it started on.
void kinetic(QAbstractItemView *view) {
#ifdef Q_OS_MACOS
    // A Mac has a trackpad (or a wheel) that scrolls lists itself, and the finger-drag scroller below can swallow its
    // clicks: nothing could be picked.
    Q_UNUSED(view);
    return;
#endif
    QScroller::grabGesture(view->viewport(), QScroller::LeftMouseButtonGesture);
    QScroller *scroller = QScroller::scroller(view->viewport());
    QScrollerProperties p = scroller->scrollerProperties();
    p.setScrollMetric(QScrollerProperties::DragStartDistance, .003);
    p.setScrollMetric(QScrollerProperties::MousePressEventDelay, .1);
    p.setScrollMetric(QScrollerProperties::VerticalOvershootPolicy, QScrollerProperties::OvershootAlwaysOff);
    p.setScrollMetric(QScrollerProperties::HorizontalOvershootPolicy, QScrollerProperties::OvershootAlwaysOff);
    scroller->setScrollerProperties(p);
}

}  // namespace

class TrackModel : public QAbstractTableModel {
public:
    using QAbstractTableModel::QAbstractTableModel;
    std::vector<DjayTrack> tracks;
    std::vector<int> decks;                       // per row: the deck it was played on (history), 0 if none
    std::map<QString, std::vector<int>> loaded;   // title ID -> the decks it is on now
    int matchKey = -1;                            // the key to mix with (djay's index), -1 when no deck says
    int rowCount(const QModelIndex &p = {}) const override { return p.isValid() ? 0 : int(tracks.size()); }
    int columnCount(const QModelIndex &p = {}) const override { return p.isValid() ? 0 : 5; }
    QVariant data(const QModelIndex &i, int role) const override {
        if (!i.isValid() || i.row() >= int(tracks.size())) return {};
        const DjayTrack &t = tracks[size_t(i.row())];
        if (role == Qt::DisplayRole) {
            switch (i.column()) {
            case 0: return decks.size() > size_t(i.row()) && decks[size_t(i.row())] ? QString::number(decks[size_t(i.row())]) : QString();
            case 1: return t.title.isEmpty() ? QStringLiteral("Untitled") : t.title;
            case 2: return t.bpm > 0 ? QString::number(t.bpm, 'f', 2) : QStringLiteral("—");
            case 3: return t.key < 0 ? QStringLiteral("—") : keyOf(t);
            case 4: return minutes(t.duration);
            }
        }
        if (role == Qt::ToolTipRole || role == Qt::AccessibleTextRole) return t.title + QStringLiteral(" — ") + t.artist;
        return {};
    }
    QVariant headerData(int section, Qt::Orientation o, int role) const override {
        static const char *names[] = {"", "TITLE", "BPM", "KEY", "TIME"};
        if (o == Qt::Horizontal && role == Qt::TextAlignmentRole && section == 1) return int(Qt::AlignLeft | Qt::AlignVCenter);
        return o == Qt::Horizontal && role == Qt::DisplayRole ? QString::fromLatin1(names[section]) : QVariant();
    }
    void replace(std::vector<DjayTrack> rows, std::vector<int> deckOf = {}) {
        beginResetModel();
        tracks = std::move(rows);
        decks = std::move(deckOf);
        endResetModel();
    }
};

class TrackDelegate : public QStyledItemDelegate {
public:
    TrackDelegate(TrackModel *model, QObject *parent) : QStyledItemDelegate(parent), model_(model) {}
    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        if (index.row() >= int(model_->tracks.size())) return;
        const DjayTrack &t = model_->tracks[size_t(index.row())];
        const QRectF r(option.rect);
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const bool selected = option.state & QStyle::State_Selected;
        p->fillRect(r, selected ? kBlue : QColor(index.row() % 2 ? "#121212" : "#0c0c0c"));
        switch (index.column()) {
        case 0: {  // the cover; on it, a streamed track or the deck a history entry was played on
            const QString deck = model_->data(index, Qt::DisplayRole).toString();
            const double side = std::min(r.height() - 8, r.width() - 8);
            const QRectF art(r.center().x() - side / 2, r.center().y() - side / 2, side, side);
            const QImage cover = Artwork::instance().get(t.path);
            const QString mark = !deck.isEmpty() ? QStringLiteral("D%1").arg(deck) : t.path.isEmpty() ? QStringLiteral("STREAM") : QString();
            if (!cover.isNull()) {
                p->setRenderHint(QPainter::SmoothPixmapTransform);
                p->drawImage(art, cover);
                if (!mark.isEmpty()) p->fillRect(art, QColor(0, 0, 0, 140));
            } else {  // an empty sleeve
                p->fillRect(art, QColor(selected ? "#1565c0" : "#1c1f23"));
                if (mark.isEmpty()) {
                    p->setPen(QPen(QColor(selected ? "#5b9be8" : "#343a41"), 1.5));
                    p->drawEllipse(art.center(), side * .3, side * .3);
                    p->drawEllipse(art.center(), side * .07, side * .07);
                }
            }
            p->setPen(QColor(selected || !cover.isNull() ? "#e8f1ff" : "#7d858e"));
            p->setFont(arial(r.height() * (mark.size() > 3 ? .18 : .24), true));
            p->drawText(art, Qt::AlignCenter, mark);
            break;
        }
        case 1: {
            double right = r.right() - 8;
            const auto it = model_->loaded.find(t.id);
            if (it != model_->loaded.end())
                for (auto d = it->second.rbegin(); d != it->second.rend(); ++d) {  // the decks this track is on now
                    const QRectF box(right - 26, r.center().y() - 13, 26, 26);
                    p->setPen(Qt::NoPen);
                    p->setBrush(selected ? Qt::white : kBlue);
                    p->drawRoundedRect(box, 3, 3);
                    p->setPen(selected ? kBlue : Qt::white);
                    p->setFont(arial(16, true));
                    p->drawText(box, Qt::AlignCenter, QString::number(*d));
                    right = box.left() - 6;
                }
            const QRectF text(r.left() + 10, r.top(), right - r.left() - 14, r.height());
            p->setFont(arial(r.height() * .32, true));
            p->setPen(Qt::white);
            p->drawText(QRectF(text.left(), text.top(), text.width(), text.height() * .5 - 1), Qt::AlignLeft | Qt::AlignBottom,
                        p->fontMetrics().elidedText(t.title.isEmpty() ? QStringLiteral("Untitled") : t.title, Qt::ElideRight, int(text.width())));
            p->setFont(arial(r.height() * .26));
            p->setPen(QColor(selected ? "#e8f1ff" : "#9aa3ad"));
            p->drawText(QRectF(text.left(), text.top() + text.height() * .5 + 4, text.width(), text.height() * .4), Qt::AlignLeft | Qt::AlignTop,
                        p->fontMetrics().elidedText(t.artist, Qt::ElideRight, int(text.width())));
            break;
        }
        case 3:
            if (t.key >= 0) {
                const QString key = keyOf(t);
                p->setFont(arial(r.height() * .3, true));
                const double w = p->fontMetrics().horizontalAdvance(key) + 18;
                const QRectF box(r.center().x() - w / 2, r.center().y() - r.height() * .22, w, r.height() * .44);
                p->setPen(Qt::NoPen);
                const bool match = djayKeysMatch(t.key, model_->matchKey);   // green only for what mixes in key
                p->setBrush(QColor(match ? "#1f9d55" : selected ? "#103a68" : "#23272c"));
                p->drawRoundedRect(box, 4, 4);
                p->setPen(match || selected ? Qt::white : QColor("#aab1b9"));
                p->drawText(box, Qt::AlignCenter, key);
                break;
            }
            [[fallthrough]];
        default:
            p->setFont(arial(r.height() * .32, index.column() == 2));
            p->setPen(selected || index.column() == 2 ? Qt::white : QColor("#c7cdd4"));
            p->drawText(r, Qt::AlignCenter, model_->data(index, Qt::DisplayRole).toString());
        }
        p->restore();
    }
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return {80, 64}; }
private:
    TrackModel *model_;
};

class CategoryModel : public QAbstractListModel {
public:
    using QAbstractListModel::QAbstractListModel;
    std::vector<Category> items;
    int rowCount(const QModelIndex &p = {}) const override { return p.isValid() ? 0 : int(items.size()); }
    QVariant data(const QModelIndex &i, int role) const override {
        if (!i.isValid() || i.row() >= int(items.size())) return {};
        return role == Qt::DisplayRole || role == Qt::AccessibleTextRole ? QVariant(items[size_t(i.row())].name) : QVariant();
    }
    void replace(std::vector<Category> rows) { beginResetModel(); items = std::move(rows); endResetModel(); }
};

class CategoryDelegate : public QStyledItemDelegate {
public:
    CategoryDelegate(CategoryModel *model, QObject *parent) : QStyledItemDelegate(parent), model_(model) {}
    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        if (index.row() >= int(model_->items.size())) return;
        const Category &item = model_->items[size_t(index.row())];
        const QRectF r(option.rect);
        const bool selected = option.state & QStyle::State_Selected;
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        p->fillRect(r, selected ? kBlue : QColor(index.row() % 2 ? "#121212" : "#0c0c0c"));
        const QRectF icon(r.left() + 18, r.center().y() - 14, 28, 28);
        p->setPen(QPen(selected ? Qt::white : QColor("#8a929b"), 2));
        p->setBrush(Qt::NoBrush);
        if (item.folder) {
            QPainterPath path;
            path.moveTo(icon.left(), icon.top() + 6);
            path.lineTo(icon.left() + 10, icon.top() + 6);
            path.lineTo(icon.left() + 13, icon.top() + 10);
            path.lineTo(icon.right(), icon.top() + 10);
            path.lineTo(icon.right(), icon.bottom() - 3);
            path.lineTo(icon.left(), icon.bottom() - 3);
            path.closeSubpath();
            p->drawPath(path);
        } else {
            for (int k = 0; k < 3; ++k) {
                const double y = icon.top() + 7 + k * 7;
                p->drawLine(QPointF(icon.left() + 7, y), QPointF(icon.right(), y));
                p->drawPoint(QPointF(icon.left() + 1, y));
            }
        }
        const double right = r.right() - (item.folder ? 34 : 18);
        const QString count = item.folder ? QString() : QLocale().toString(item.count);
        p->setFont(arial(r.height() * .3));
        const double cw = count.isEmpty() ? 0 : p->fontMetrics().horizontalAdvance(count) + 12;
        p->setPen(QColor(selected ? "#e8f1ff" : "#7d858e"));
        p->drawText(QRectF(right - cw, r.top(), cw, r.height()), Qt::AlignRight | Qt::AlignVCenter, count);
        p->setFont(arial(r.height() * .36));
        p->setPen(item.match && !selected ? QColor("#3ddc84") : QColor(Qt::white));
        const double nameW = right - cw - icon.right() - 24;
        p->drawText(QRectF(icon.right() + 18, r.top(), nameW, r.height()), Qt::AlignLeft | Qt::AlignVCenter,
                    p->fontMetrics().elidedText(item.name, Qt::ElideRight, int(nameW - 6)));
        if (item.folder) {
            p->setPen(QPen(QColor(selected ? "#e8f1ff" : "#7d858e"), 2.5));
            const double x = r.right() - 22, y = r.center().y();
            p->drawLine(QPointF(x - 6, y - 8), QPointF(x + 2, y));
            p->drawLine(QPointF(x + 2, y), QPointF(x - 6, y + 8));
        }
        p->restore();
    }
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return {80, 64}; }
private:
    CategoryModel *model_;
};

// A category tile in the left column: a drawn icon over a small bold label.
class NavTile : public QAbstractButton {
public:
    NavTile(const QString &kind, QWidget *parent = nullptr) : QAbstractButton(parent), kind_(kind) {
        setFixedWidth(76);
        setMinimumHeight(54);   // lower on a short screen, so every tile stays on it
        setMaximumHeight(64);
        setAccessibleName(QStringLiteral("Browse by %1").arg(kind.toLower()));
        setFocusPolicy(Qt::NoFocus);
        setCursor(Qt::PointingHandCursor);
    }
    void setOn(bool on) { if (on != on_) { on_ = on; update(); } }
    QSize sizeHint() const override { return {76, 64}; }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF r = QRectF(rect()).adjusted(5, 3, -5, -3);
        if (on_ || isDown()) {
            p.setPen(Qt::NoPen);
            p.setBrush(on_ ? kBlue : QColor("#1d2733"));
            p.drawRoundedRect(r, 6, 6);
        }
        const QColor ink = on_ ? Qt::white : QColor("#b9bfc6");
        const QRectF icon(r.center().x() - 12, r.top() + 6, 24, 24);
        p.setPen(QPen(ink, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        const QPointF c = icon.center();
        if (kind_ == "PLAYLIST") {
            for (int i = 0; i < 3; ++i) {
                const double y = icon.top() + 5 + i * 7;
                p.drawLine(QPointF(icon.left() + 6, y), QPointF(icon.right(), y));
                p.drawPoint(QPointF(icon.left(), y));
            }
        } else if (kind_ == "TRACK") {
            p.drawEllipse(QPointF(icon.left() + 6, icon.bottom() - 5), 5, 4);
            p.drawLine(QPointF(icon.left() + 11, icon.bottom() - 5), QPointF(icon.left() + 11, icon.top() + 1));
            p.drawLine(QPointF(icon.left() + 11, icon.top() + 1), QPointF(icon.right() - 2, icon.top() + 5));
        } else if (kind_ == "ARTIST") {
            p.drawEllipse(QPointF(c.x(), icon.top() + 7), 6, 6);
            p.drawArc(QRectF(icon.left() + 2, icon.top() + 15, 20, 18), 0, 180 * 16);
        } else if (kind_ == "ALBUM") {
            p.drawEllipse(c, 11, 11);
            p.drawEllipse(c, 3, 3);
        } else if (kind_ == "KEY") {
            p.drawEllipse(QPointF(icon.left() + 7, c.y()), 6, 6);
            p.drawLine(QPointF(icon.left() + 13, c.y()), QPointF(icon.right(), c.y()));
            p.drawLine(QPointF(icon.right() - 4, c.y()), QPointF(icon.right() - 4, c.y() + 6));
            p.drawLine(QPointF(icon.right() - 9, c.y()), QPointF(icon.right() - 9, c.y() + 4));
        } else if (kind_ == "REKORDBOX") {
            p.drawEllipse(c, 11, 11);
            p.drawEllipse(c, 3, 3);
            p.drawLine(QPointF(c.x() + 3, c.y()), QPointF(c.x() + 11, c.y()));
        } else if (kind_ == "HISTORY") {
            p.drawEllipse(c, 11, 11);
            p.drawLine(c, QPointF(c.x(), icon.top() + 5));
            p.drawLine(c, QPointF(c.x() + 6, c.y() + 2));
        } else if (kind_ == "BEATPORT") {  // streaming: a play button in a circle
            p.drawEllipse(c, 11, 11);
            const QPointF tri[] = {{c.x() - 3.5, c.y() - 6}, {c.x() - 3.5, c.y() + 6}, {c.x() + 6.5, c.y()}};
            p.drawPolygon(tri, 3);
        } else if (kind_ == "SPOTIFY") {  // streaming: sound waves
            for (int k = 0; k < 3; ++k) {
                const double rr = 4 + k * 4.5;
                p.drawArc(QRectF(icon.left() + 2 - rr, c.y() - rr, 2 * rr, 2 * rr), -50 * 16, 100 * 16);
            }
            p.drawPoint(QPointF(icon.left() + 2, c.y()));
        } else if (kind_ == "USB") {  // a USB stick: its plug and its body
            p.drawRect(QRectF(c.x() - 4, icon.top() + 1, 8, 7));
            p.drawRoundedRect(QRectF(c.x() - 7, icon.top() + 8, 14, 17), 3, 3);
        } else if (kind_ == "SEARCH") {
            p.drawEllipse(QPointF(icon.left() + 9, icon.top() + 9), 8, 8);
            p.drawLine(QPointF(icon.left() + 15, icon.top() + 15), QPointF(icon.right() - 1, icon.bottom() - 1));
        }
        p.setPen(ink);
        p.setFont(arial(10, true));
        p.drawText(QRectF(r.left(), icon.bottom() + 5, r.width(), 14), Qt::AlignCenter, kind_);
    }
private:
    QString kind_;
    bool on_ = false;
};

// LOAD over the deck's number, as large as a thumb; dimmed while that deck can't take a track.
class DeckButton : public QAbstractButton {
public:
    explicit DeckButton(int deck, QWidget *parent = nullptr) : QAbstractButton(parent), deck_(deck) {
        setObjectName(QStringLiteral("load%1").arg(deck + 1));
        setFixedSize(104, 80);
        setAccessibleName(QStringLiteral("Load the selected track on deck %1").arg(deck + 1));
        setCursor(Qt::PointingHandCursor);
    }
    void setLocked(bool locked) { if (locked != locked_) { locked_ = locked; update(); } }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF r = QRectF(rect()).adjusted(1, 1, -1, -1);
        const bool live = isEnabled() && !locked_;
        p.setPen(QPen(QColor(live ? "#4a5058" : "#24272b"), 1));
        p.setBrush(isDown() && live ? kBlue : QColor(live ? "#1b1b1b" : "#101010"));
        p.drawRoundedRect(r, 8, 8);
        p.setPen(live ? Qt::white : QColor("#4a4f55"));
        p.setFont(arial(12, true));
        p.drawText(QRectF(r.left(), r.top() + 6, r.width(), 16), Qt::AlignCenter, QStringLiteral("LOAD"));
        p.setFont(arial(36, true));
        p.drawText(QRectF(r.left(), r.top() + 20, r.width(), r.height() - 22), Qt::AlignCenter, QString::number(deck_ + 1));
    }
private:
    int deck_;
    bool locked_ = false;
};

// The selected track and the decks it can go to.
class LoadBar : public QFrame {
public:
    explicit LoadBar(QWidget *parent = nullptr) : QFrame(parent) {
        setObjectName("loadbar");
        setFixedHeight(104);
    }
    void setTrack(const std::optional<DjayTrack> &t) { track_ = t; update(); }
    QWidget *decks = nullptr;
protected:
    void paintEvent(QPaintEvent *e) override {
        QFrame::paintEvent(e);
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const double x = 18, width = std::max(40.0, (decks ? decks->geometry().left() - 16 : this->width() / 2.0) - x);
        if (!track_) {
            p.setPen(QColor("#5b636d"));
            p.setFont(arial(17));
            p.drawText(QRectF(x, 0, width, height()), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Tap a track, then a deck"));
            return;
        }
        p.setPen(Qt::white);
        p.setFont(arial(21, true));
        p.drawText(QRectF(x, 12, width, 30), Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(track_->title, Qt::ElideRight, int(width)));
        p.setPen(QColor("#9aa3ad"));
        p.setFont(arial(17));
        p.drawText(QRectF(x, 42, width, 24), Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(track_->artist, Qt::ElideRight, int(width)));
        p.setPen(QColor("#d6dade"));
        p.setFont(arial(15, true));
        QStringList detail;
        if (track_->bpm > 0) detail << QStringLiteral("%1 BPM").arg(track_->bpm, 0, 'f', 2);
        if (track_->key >= 0) detail << keyOf(*track_);
        detail << minutes(track_->duration);
        if (track_->path.isEmpty()) detail << QStringLiteral("STREAMED");
        p.drawText(QRectF(x, 68, width, 22), Qt::AlignLeft | Qt::AlignVCenter, detail.join(QStringLiteral("   ")));
    }
private:
    std::optional<DjayTrack> track_;
};

// Wave's own keyboard, for the search box.
class TouchKeyboard : public QWidget {
public:
    explicit TouchKeyboard(QLineEdit *target, QWidget *parent = nullptr) : QWidget(parent), target_(target) {
        setObjectName("keyboard");
        setAttribute(Qt::WA_StyledBackground);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(10, 10, 10, 10);
        layout->setSpacing(6);
        for (const char *chars : {"1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm"}) {
            auto *row = new QHBoxLayout;
            row->setSpacing(6);
            for (const char *c = chars; *c; ++c) {
                const QChar ch(*c);
                QPushButton *k = key(QString(ch), [this, ch] { target_->insert(shift_ ? QString(ch.toUpper()) : QString(ch)); });
                letters_.emplace_back(k, ch);
                row->addWidget(k);
            }
            layout->addLayout(row);
        }
        auto *row = new QHBoxLayout;
        QPushButton *shift = key(QStringLiteral("SHIFT"), [this] {
            shift_ = !shift_;
            for (auto &[k, c] : letters_) k->setText(shift_ ? QString(c.toUpper()) : QString(c));
        });
        shift->setCheckable(true);
        row->addWidget(shift);
        for (const char *t : {"-", "'", "/", "."}) row->addWidget(key(QString::fromLatin1(t), [this, t] { target_->insert(QString::fromLatin1(t)); }));
        row->addWidget(key(QStringLiteral("SPACE"), [this] { target_->insert(QStringLiteral(" ")); }), 3);
        QPushButton *del = key(QStringLiteral("DELETE"), [this] { target_->backspace(); });
        del->setAutoRepeat(true);
        row->addWidget(del);
        row->addWidget(key(QStringLiteral("CLEAR"), [this] { target_->clear(); }));
        row->addWidget(key(QStringLiteral("DONE"), [this] { hide(); }));
        layout->addLayout(row);
        hide();
    }
private:
    QPushButton *key(const QString &text, std::function<void()> action) {
        auto *b = new QPushButton(text);
        b->setMinimumHeight(52);
        b->setFocusPolicy(Qt::NoFocus);
        connect(b, &QPushButton::clicked, this, action);
        return b;
    }
    QLineEdit *target_;
    bool shift_ = false;
    std::vector<std::pair<QPushButton *, QChar>> letters_;
};

// A press and release in the same place on a list is a tap: it picks the row under it, even where a scroller held
// the press back. A drag (scrolling) picks nothing.
class TapPicker : public QObject {
public:
    TapPicker(QAbstractItemView *view, std::function<void(int)> tapped) : QObject(view), view_(view), tapped_(std::move(tapped)) {
        view->viewport()->installEventFilter(this);
    }
protected:
    bool eventFilter(QObject *, QEvent *e) override {
        if (e->type() == QEvent::MouseButtonPress) {
            pressedAt_ = static_cast<QMouseEvent *>(e)->position();
        } else if (e->type() == QEvent::MouseButtonRelease && pressedAt_) {
            const QPointF at = static_cast<QMouseEvent *>(e)->position();
            if ((at - *pressedAt_).manhattanLength() < 12) {
                const QModelIndex i = view_->indexAt(at.toPoint());
                if (i.isValid()) tapped_(i.row());
            }
            pressedAt_.reset();
        }
        return false;
    }
private:
    QAbstractItemView *view_;
    std::function<void(int)> tapped_;
    std::optional<QPointF> pressedAt_;
};

// --- The page ------------------------------------------------------------------------------------

BrowserPage::BrowserPage(QWidget *parent)
    : QWidget(parent), library_(std::make_shared<std::unique_ptr<DjayLibrary>>()), snapshot_(std::make_shared<LibrarySnapshot>()) {
    setObjectName("browser");
    setAttribute(Qt::WA_StyledBackground);
    worker_.setMaxThreadCount(1);
    auto *outer = new QHBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    auto *nav = new QFrame;
    nav->setObjectName("browserNav");
    auto *column = new QVBoxLayout(nav);
    column->setContentsMargins(0, 2, 0, 2);
    column->setSpacing(2);
    for (const char *kind : {"TRACK", "PLAYLIST", "ARTIST", "KEY", "HISTORY", "REKORDBOX", "USB", "SEARCH"}) {
        auto *tile = new NavTile(QString::fromLatin1(kind));
        connect(tile, &QAbstractButton::clicked, this, [this, kind] { openCategory(QString::fromLatin1(kind)); });
        tiles_[QString::fromLatin1(kind)] = tile;
        column->addWidget(tile);
    }
#ifdef Q_OS_WIN
    // djay's streaming services: their lists, sign-in and streams are djay's own, so these open djay there.
    for (const auto &[kind, name] : {std::pair{"BEATPORT", "Beatport"}, std::pair{"SPOTIFY", "Spotify"}}) {
        auto *tile = new NavTile(QString::fromLatin1(kind));
        tile->setAccessibleName(QStringLiteral("Open djay on %1").arg(QLatin1String(name)));
        connect(tile, &QAbstractButton::clicked, this, [this, source = QString::fromLatin1(kind).toLower()] { emit streamingRequested(source); });
        column->addWidget(tile);
    }
#endif
    column->addStretch(1);
    outer->addWidget(nav);

    auto *main = new QVBoxLayout;
    main->setContentsMargins(0, 0, 0, 0);
    main->setSpacing(0);
    outer->addLayout(main, 1);
    auto *top = new QFrame;
    top->setObjectName("browserTop");
    auto *bar = new QHBoxLayout(top);
    bar->setContentsMargins(14, 8, 14, 8);
    bar->setSpacing(12);
    back_ = button(QStringLiteral("‹"));
    back_->setObjectName("back");
    back_->setAccessibleName(QStringLiteral("Back"));
    back_->setFixedSize(52, 52);
    connect(back_, &QPushButton::clicked, this, [this] { goBack(); });
    bar->addWidget(back_);
    crumbs_ = new QWidget;
    crumbs_->setObjectName("crumbs");
    crumbRow_ = new QHBoxLayout(crumbs_);
    crumbRow_->setContentsMargins(0, 0, 0, 0);
    crumbRow_->setSpacing(2);
    bar->addWidget(crumbs_, 1);
    search_ = new QLineEdit;
    search_->setPlaceholderText(QStringLiteral("Search title or artist"));
    search_->setAccessibleName(QStringLiteral("Search djay's library"));
    search_->setClearButtonEnabled(true);
    search_->setMinimumHeight(52);
    search_->setMinimumWidth(260);
    bar->addWidget(search_, 1);
    QPushButton *keys = button(QStringLiteral("ABC"));
    keys->setObjectName("keys");
    keys->setAccessibleName(QStringLiteral("Show the on-screen keyboard"));
    keys->setFixedSize(60, 52);
    bar->addWidget(keys);
    QPushButton *refresh = button(QStringLiteral("↻"));
    refresh->setObjectName("keys");
    refresh->setAccessibleName(QStringLiteral("Read djay's library again"));
    refresh->setFixedSize(60, 52);
    connect(refresh, &QPushButton::clicked, this, &BrowserPage::reload);
    bar->addWidget(refresh);
    main->addWidget(top);

    stack_ = new QStackedWidget;
    main->addWidget(stack_, 1);
    categories_ = new CategoryModel(this);
    list_ = new QListView;
    list_->setModel(categories_);
    list_->setItemDelegate(new CategoryDelegate(categories_, list_));
    list_->setUniformItemSizes(true);
    list_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    list_->setAccessibleName(QStringLiteral("Browse list"));
    new TapPicker(list_, [this](int row) {
        list_->setCurrentIndex(categories_->index(row));
        tapped(row);
    });
    kinetic(list_);
    stack_->addWidget(list_);
    model_ = new TrackModel(this);
    table_ = new QTableView;
    connect(&Artwork::instance(), &Artwork::ready, this, [this] { table_->viewport()->update(); });
    table_->setAccessibleName(QStringLiteral("Tracks; tap a heading to sort"));
    table_->setModel(model_);
    table_->setItemDelegate(new TrackDelegate(model_, table_));
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    table_->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    table_->setShowGrid(false);
    table_->setWordWrap(false);
    table_->verticalHeader()->hide();
    table_->verticalHeader()->setDefaultSectionSize(64);
    QHeaderView *header = table_->horizontalHeader();
    header->setMinimumHeight(40);
    header->setSectionResizeMode(0, QHeaderView::Fixed);
    table_->setColumnWidth(0, 72);
    header->setSectionResizeMode(1, QHeaderView::Stretch);
    for (auto [col, w] : {std::pair{2, 110}, {3, 100}, {4, 96}}) {
        header->setSectionResizeMode(col, QHeaderView::Fixed);
        table_->setColumnWidth(col, w);
    }
    header->setSectionsClickable(true);
    header->setSortIndicator(1, Qt::AscendingOrder);
    header->setSortIndicatorShown(true);
    connect(header, &QHeaderView::sectionClicked, this, &BrowserPage::sortBy);
    kinetic(table_);
    connect(table_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] { selectionChanged(); });
    // A tap picks a track; a second tap on it soon after loads it, as on a deck's browser.
    new TapPicker(table_, [this](int row) {
        const auto was = selectedTrack();
        if (table_->selectionModel()->selectedRows().value(0).row() != row || !was) table_->selectRow(row);
        const double t = now();
        if (was && lastTrackTap_ && lastTrackTap_->first == row && t - lastTrackTap_->second < kDoubleTap) {
            lastTrackTap_.reset();
            load(-1);
            return;
        }
        lastTrackTap_ = {row, t};
    });
    stack_->addWidget(table_);

    keyboard_ = new TouchKeyboard(search_);
    main->addWidget(keyboard_);
    connect(keys, &QPushButton::clicked, this, &BrowserPage::toggleKeyboard);
    message_ = new QLabel(QStringLiteral("Reading djay's library…"));
    message_->setObjectName("message");
    main->addWidget(message_);
    loadBar_ = new LoadBar;
    auto *loads = new QHBoxLayout(loadBar_);
    loads->setContentsMargins(14, 12, 14, 12);
    loads->addStretch(1);
    auto *decks = new QWidget;
    deckRow_ = new QHBoxLayout(decks);
    deckRow_->setContentsMargins(0, 0, 0, 0);
    deckRow_->setSpacing(10);
    for (int idx = 0; idx < 4; ++idx) {
        auto *b = new DeckButton(idx);
        b->setEnabled(false);
        b->setFocusPolicy(Qt::NoFocus);
        connect(b, &QAbstractButton::clicked, this, [this, idx] { load(idx); });
        deckRow_->addWidget(b);
        deckButtons_[size_t(idx)] = b;
    }
    loadBar_->decks = decks;
    loads->addWidget(decks);
    main->addWidget(loadBar_);

    debounce_ = new QTimer(this);
    debounce_->setSingleShot(true);
    debounce_->setInterval(180);
    connect(debounce_, &QTimer::timeout, this, &BrowserPage::refreshView);
    connect(search_, &QLineEdit::textChanged, this, [this] { debounce_->start(); });
    sticks_ = new QTimer(this);
    sticks_->setInterval(1500);
    connect(sticks_, &QTimer::timeout, this, &BrowserPage::checkSticks);
    sticks_->start();
    navigate({"tracks", {}}, QStringLiteral("TRACKS"), false);
    selectionChanged();
    reload();
}

BrowserPage::~BrowserPage() { shutdown(); }

void BrowserPage::shutdown() {
    closed_ = true;
    worker_.clear();
    worker_.waitForDone(3000);
    stickPool_.waitForDone(3000);
}

int BrowserPage::trackCount() const { return int(snapshot_->tracks.size()); }

void BrowserPage::checkSticks() {
    if (reading_ || checkingSticks_ || closed_) return;
    checkingSticks_ = true;
    auto *watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        watcher->deleteLater();
        checkingSticks_ = false;
        if (watcher->result() != snapshot_->sticks) reload();
    });
    watcher->setFuture(QtConcurrent::run(&stickPool_, [] { return stickSignature(); }));   // a slow drive never holds the screen
}

void BrowserPage::reload() {
    if (reading_ || closed_) return;
    reading_ = true;
    auto library = library_;
    auto *watcher = new QFutureWatcher<std::shared_ptr<const LibrarySnapshot>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        watcher->deleteLater();
        reading_ = false;
        // The stick folder being looked into, to see afterwards that it is still the same stick.
        const QString source = view_.id.startsWith(QLatin1String("rbu")) ? view_.id.section(':', 0, 0) + QStringLiteral(":root") : QString();
        auto sourceName = [this, &source] {
            for (const DjayPlaylist &p : snapshot_->playlists) if (p.id == source) return p.name;
            return QString();
        };
        const QString before = source.isEmpty() ? QString() : sourceName();
        snapshot_ = watcher->result();
        if (!snapshot_->error.isEmpty()) message_->setText(snapshot_->error);
        else message_->setText(QStringLiteral("%1 tracks · %2").arg(QLocale().toString(int(snapshot_->tracks.size())), snapshot_->summary));
        std::vector<DjayTrack> files;
        for (const auto &[id, t] : snapshot_->tracks)
            // djay's own entry of a file it was handed is only the file's name; a library's title is more than that,
            // with or without an artist
            if (!t.path.isEmpty() && (!t.artist.isEmpty() || t.title != QFileInfo(t.path).completeBaseName())) files.push_back(t);
        emit tracksRead(files);
        // A source tapped before the reading was done: open it now, as the tap would have.
        if (view_.kind == "sources") openCategory(view_.id);
        else if (!source.isEmpty() && sourceName() != before) openCategory(kind_);   // pulled, or another in its place
        else refreshView();
    });
    watcher->setFuture(QtConcurrent::run(&worker_, [library]() -> std::shared_ptr<const LibrarySnapshot> {
        auto s = std::make_shared<LibrarySnapshot>();
        s->sticks = stickSignature();   // taken before the reading: a change during it is seen at the next check
        QString error;
        if (!*library) {
            const QString file = djayLibraryFile();
            if (!file.isEmpty()) *library = DjayLibrary::open(file, &error);
        }
        if (*library && !(*library)->refresh(&error)) library->reset();  // opened afresh next time
        if (*library) {
            s->tracks = (*library)->tracks();
            s->playlists = (*library)->playlists();
            s->history = (*library)->history();
        }
        // Rekordbox's collection and any USB stick, beside djay's own.
        QElapsedTimer taken;
        taken.start();
        RekordboxContent rb = readRekordbox();
        qInfo() << "Rekordbox and sticks read in" << taken.elapsed() << "ms:" << rb.tracks.size() << "tracks";
        // djay knows a file it was handed only by its file name: the title and artist Rekordbox has for it serve both
        std::map<QString, QString> byFile;
        for (const auto &[id, t] : rb.tracks) byFile.emplace(QDir::fromNativeSeparators(t.path).toLower(), id);
        for (auto &[id, t] : s->tracks) {
            const auto it = t.path.isEmpty() ? byFile.end() : byFile.find(QDir::fromNativeSeparators(t.path).toLower());
            if (it == byFile.end() || it->second == id) continue;
            const DjayTrack &known = rb.tracks.at(it->second);
            t.title = known.title;
            t.artist = known.artist;
            if (!(t.duration > 0)) t.duration = known.duration;
            s->repeated.insert(id);
        }
        for (auto &[id, t] : rb.tracks) s->tracks.emplace(id, t);
        s->playlists.insert(s->playlists.end(), rb.playlists.begin(), rb.playlists.end());
        {
            QStringList sticks;
            for (const DjayPlaylist &p : rb.playlists)
                if (p.id.endsWith(QLatin1String("root")) && p.name.startsWith(QLatin1String("USB: "))) sticks << p.name.mid(5);
            const bool collection = std::any_of(rb.playlists.begin(), rb.playlists.end(), [](const DjayPlaylist &p) { return p.id == QLatin1String("rbc:root"); });
            const int own = *library ? int((*library)->tracks().size()) : 0;
            s->summary = QStringLiteral("djay: %1 · Rekordbox: %2 · USB: %3")
                             .arg(*library ? QLocale().toString(own) + QStringLiteral(" tracks") : QStringLiteral("library not found in ") + QDir::toNativeSeparators(djayLibraryFolder()))
                             .arg(collection ? QStringLiteral("collection read") : QStringLiteral("not installed"))
                             .arg(sticks.isEmpty() ? QStringLiteral("no stick with a Rekordbox export") : sticks.join(QStringLiteral(", ")));
        }
        if (s->tracks.empty()) {
            s->error = !rb.error.isEmpty() ? rb.error
                       : error.isEmpty() ? QStringLiteral("No library found: djay's is in %1").arg(QDir::toNativeSeparators(djayLibraryFolder())) : error;
        }
        return s;
    }));
}

void BrowserPage::setHeading() {
    while (QLayoutItem *item = crumbRow_->takeAt(0)) {
        if (QWidget *w = item->widget()) { w->hide(); w->deleteLater(); }
        delete item;
    }
    std::vector<std::pair<QString, int>> levels;
    for (size_t n = 0; n < trail_.size(); ++n) levels.emplace_back(trail_[n].first, int(n));
    if (levels.size() > 3) levels = {{QStringLiteral("…"), int(trail_.size()) - 3}, levels[levels.size() - 2], levels.back()};
    auto shortText = [](const QString &t) { return t.size() <= 22 ? t : t.left(20) + QStringLiteral("…"); };
    for (const auto &[text, level] : levels) {
        QPushButton *crumb = button(shortText(text));
        crumb->setToolTip(text);
        crumb->setObjectName("crumb");
        crumb->setFocusPolicy(Qt::NoFocus);
        connect(crumb, &QPushButton::clicked, this, [this, level = level] { backTo(level); });
        crumbRow_->addWidget(crumb);
        auto *arrow = new QLabel(QStringLiteral("›"));
        arrow->setObjectName("crumbArrow");
        crumbRow_->addWidget(arrow);
    }
    auto *here = new QLabel(shortText(title_));
    here->setObjectName("crumbHere");
    crumbRow_->addWidget(here);
    crumbRow_->addStretch(1);
    back_->setEnabled(!trail_.empty());
    for (auto &[kind, tile] : tiles_) tile->setOn(kind == kind_);
}

void BrowserPage::navigate(const View &view, const QString &title, bool remember) {
    if (remember) trail_.emplace_back(title_, view_);
    view_ = view;
    title_ = title;
    table_->clearSelection();
    setHeading();
    refreshView();
}

void BrowserPage::openCategory(const QString &kind) {
    kind_ = kind;
    trail_.clear();
    search_->clear();   // another tab starts fresh: a search left behind would hide what it holds
    if (kind == "SEARCH") {
        navigate({"tracks", {}}, QStringLiteral("SEARCH"), false);
        focusSearch();
        return;
    }
    if (kind == "REKORDBOX" || kind == "USB") {
        // A source of its own, not a playlist: Rekordbox's collection, or the USB sticks to choose from.
        std::vector<QString> roots;
        for (const DjayPlaylist &p : snapshot_->playlists)
            if (p.parent.isEmpty() && p.folder && (kind == "REKORDBOX" ? p.id == QLatin1String("rbc:root") : p.id.startsWith(QLatin1String("rbu"))) && p.id.endsWith(QLatin1String("root")))
                roots.push_back(p.id);
        if (roots.size() == 1 && kind == "REKORDBOX") {   // a stick is always chosen from the list, even a lone one
            for (const DjayPlaylist &p : snapshot_->playlists) if (p.id == roots[0]) { navigate({"playlists", p.id}, p.name.toUpper(), false); return; }
        }
        navigate({"sources", kind}, kind == "USB" ? QStringLiteral("USB") : QStringLiteral("REKORDBOX"), false);
        return;
    }
    static const std::map<QString, std::pair<const char *, const char *>> views = {
        {"TRACK", {"tracks", "TRACKS"}}, {"PLAYLIST", {"playlists", "PLAYLISTS"}}, {"ARTIST", {"artists", "ARTISTS"}},
        {"KEY", {"keys", "KEYS"}}, {"HISTORY", {"history", "HISTORY"}}};
    const auto it = views.find(kind);
    if (it == views.end()) return;
    navigate({QString::fromLatin1(it->second.first), {}}, QString::fromLatin1(it->second.second), false);
}

void BrowserPage::refreshView() {
    const LibrarySnapshot &s = *snapshot_;
    const QString query = normalised(search_->text());
    auto matches = [&](const DjayTrack &t) {
        if (query.isEmpty()) return true;
        const QString hay = normalised(t.title + ' ' + t.artist + ' ' + t.album + ' ' + t.genre);
        for (const QString &word : query.split(' ', Qt::SkipEmptyParts))
            if (!hay.contains(word)) return false;
        return true;
    };
    // Lists (playlists, artists, keys, sessions) when not searching; tracks otherwise.
    const bool sourceList = view_.kind == "sources";
    const bool listing = sourceList || (query.isEmpty() && view_.id.isEmpty() && view_.kind != "tracks");
    const bool folderShown = view_.kind == "playlists" && !view_.id.isEmpty() && [&] {
        for (const DjayPlaylist &p : s.playlists) if (p.id == view_.id) return p.folder;
        return false;
    }();
    if (listing || (folderShown && query.isEmpty())) {
        std::vector<Category> items;
        if (sourceList) {
            for (const DjayPlaylist &p : s.playlists)
                if (p.parent.isEmpty() && p.folder && p.id.endsWith(QLatin1String("root")) && (view_.id == "USB" ? p.id.startsWith(QLatin1String("rbu")) : p.id == QLatin1String("rbc:root")))
                    items.push_back({p.id, p.name.startsWith(QLatin1String("USB: ")) ? p.name.mid(5) : p.name, 0, true});
            if (items.empty()) message_->setText(view_.id == "USB" ? QStringLiteral("No USB stick with a Rekordbox export is plugged in") : QStringLiteral("Rekordbox's collection wasn't found on this computer"));
        } else if (view_.kind == "playlists") {
            QString root;
            for (const DjayPlaylist &p : s.playlists) if (p.id == QLatin1String("mediaItemPlaylist-root")) root = p.id;
            const QString parent = view_.id.isEmpty() ? root : view_.id;
            for (const DjayPlaylist &p : s.playlists) {
                // Rekordbox and USB have their own tiles: left out of djay's top level, but listed inside their own folders.
                if (p.id == root || (view_.id.isEmpty() && p.id.startsWith(QLatin1String("rb")))) continue;
                const bool top = p.parent.isEmpty() || p.parent == root;
                if (parent == root ? top : p.parent == parent) items.push_back({p.id, p.name.isEmpty() ? QStringLiteral("Untitled") : p.name, int(p.tracks.size()), p.folder});
            }
        } else if (view_.kind == "artists") {
            std::map<QString, std::pair<QString, int>> byArtist;
            for (const auto &[id, t] : s.tracks) {
                if (s.repeated.count(id)) continue;
                const QString a = t.artist.isEmpty() ? QStringLiteral("(no artist)") : t.artist;
                auto &e = byArtist[normalised(a)];
                if (e.first.isEmpty()) e.first = a;
                ++e.second;
            }
            for (const auto &[key, e] : byArtist) items.push_back({e.first, e.first, e.second, false});
        } else if (view_.kind == "keys") {
            std::map<int, int> byKey;
            for (const auto &[id, t] : s.tracks) if (t.key >= 0 && !s.repeated.count(id)) ++byKey[t.key];
            std::vector<int> order;
            for (const auto &[k, n] : byKey) order.push_back(k);
            // By the wheel: 1A, 1B, 2A...
            std::sort(order.begin(), order.end(), [](int a, int b) {
                const QString ca = djayKeyCamelot(a), cb = djayKeyCamelot(b);
                const int na = ca.chopped(1).toInt(), nb = cb.chopped(1).toInt();
                return na != nb ? na < nb : ca.back() < cb.back();
            });
            if (model_->matchKey >= 0) {   // first: everything that mixes with the deck being mixed from
                int count = 0;
                for (const auto &[k, c] : byKey)
                    if (djayKeysMatch(k, model_->matchKey)) count += c;
                items.push_back({QStringLiteral("~match"), matchName(), count, false, true});
            }
            // By the name shown: where djay writes a minor key as its relative major, the two are one entry.
            for (int k : order) {
                const QString name = keyText(djayKeyName(k));
                if (!items.empty() && items.back().id == name) items.back().count += byKey[k];
                else items.push_back({name, name, byKey[k], false, djayKeysMatch(k, model_->matchKey)});
            }
        } else if (view_.kind == "history") {
            for (const DjayHistory &h : s.history)
                items.push_back({h.id, QLocale().toString(h.start, QLocale::ShortFormat) + (h.device.isEmpty() ? QString() : QStringLiteral("  ·  ") + h.device),
                                 int(h.tracks.size()), false});
        }
        categories_->replace(items);
        stack_->setCurrentWidget(list_);
        if (s.error.isEmpty()) {   // no track count from the view before left standing under a list
            if (!items.empty()) message_->clear();
            else if (!sourceList) message_->setText(reading_ ? QStringLiteral("Reading your libraries…") : QStringLiteral("Nothing here"));
        }
        return;
    }
    // Tracks: the whole library, a playlist, an artist, a key or a session; filtered by the search.
    std::vector<DjayTrack> rows;
    std::vector<int> decks;
    bool ordered = false;  // a playlist or a session keeps its own order until a heading is tapped
    auto add = [&](const QString &id, int deck = 0) {
        const auto it = s.tracks.find(id);
        if (it == s.tracks.end() || !matches(it->second)) return;
        rows.push_back(it->second);
        decks.push_back(deck);
    };
    if (folderShown) {   // searching inside a folder (a stick, a folder of playlists): everything it holds, once
        std::set<QString> inside{view_.id}, found;
        for (bool grew = true; grew;) {
            grew = false;
            for (const DjayPlaylist &p : s.playlists) if (inside.count(p.parent)) grew = inside.insert(p.id).second || grew;
        }
        for (const DjayPlaylist &p : s.playlists)
            if (inside.count(p.id)) for (const QString &id : p.tracks) if (found.insert(id).second) add(id);
    } else if (view_.kind == "playlists" && !view_.id.isEmpty()) {
        for (const DjayPlaylist &p : s.playlists) if (p.id == view_.id) for (const QString &id : p.tracks) add(id);
        ordered = true;
    } else if (view_.kind == "history" && !view_.id.isEmpty()) {
        for (const DjayHistory &h : s.history) if (h.id == view_.id) for (const auto &[id, deck] : h.tracks) add(id, deck);
        ordered = true;
    } else {
        for (const auto &[id, t] : s.tracks) {
            if (s.repeated.count(id)) continue;
            if (view_.kind == "artists" && !view_.id.isEmpty() && normalised(t.artist.isEmpty() ? QStringLiteral("(no artist)") : t.artist) != normalised(view_.id)) continue;
            if (view_.kind == "keys" && view_.id == QLatin1String("~match")) { if (!djayKeysMatch(t.key, model_->matchKey)) continue; }
            else if (view_.kind == "keys" && !view_.id.isEmpty() && (t.key < 0 || keyText(djayKeyName(t.key)) != view_.id)) continue;
            add(id);
        }
    }
    if (!ordered || sort_.first != 1 || sort_.second) {
        QCollator collator;
        collator.setCaseSensitivity(Qt::CaseInsensitive);
        collator.setNumericMode(true);
        std::vector<size_t> idx(rows.size());
        for (size_t i = 0; i < idx.size(); ++i) idx[i] = i;
        const int col = sort_.first;
        auto less = [&](size_t a, size_t b) {
            const DjayTrack &x = rows[a], &y = rows[b];
            switch (col) {
            case 2: return x.bpm < y.bpm;
            case 3: return djayKeyCamelot(x.key) < djayKeyCamelot(y.key);
            case 4: return x.duration < y.duration;
            default: {
                const int c = collator.compare(x.title, y.title);
                return c ? c < 0 : collator.compare(x.artist, y.artist) < 0;
            }
            }
        };
        if (!(ordered && col == 1 && !sort_.second)) {
            std::stable_sort(idx.begin(), idx.end(), [&](size_t a, size_t b) { return sort_.second ? less(b, a) : less(a, b); });
            std::vector<DjayTrack> r2;
            std::vector<int> d2;
            for (size_t i : idx) { r2.push_back(rows[i]); d2.push_back(decks[i]); }
            rows.swap(r2);
            decks.swap(d2);
        }
    }
    const auto selected = selectedTrack();
    model_->replace(rows, decks);
    stack_->setCurrentWidget(table_);
    if (selected)
        for (size_t i = 0; i < model_->tracks.size(); ++i)
            if (model_->tracks[i].id == selected->id) { table_->selectRow(int(i)); break; }
    if (s.error.isEmpty())
        message_->setText(rows.empty() ? (reading_ ? QStringLiteral("Reading your libraries…") : query.isEmpty() ? QStringLiteral("No tracks here") : QStringLiteral("Nothing matches “%1”").arg(search_->text()))
                                       : QStringLiteral("%1 %2").arg(QLocale().toString(int(rows.size())), rows.size() == 1 ? QStringLiteral("track") : QStringLiteral("tracks")));
    selectionChanged();
}

QString BrowserPage::matchName() const {
    return QStringLiteral("In key with deck %1 (%2)").arg(matchDeck_ + 1).arg(keyText(djayKeyName(model_->matchKey)));
}

void BrowserPage::setMatchKey(int key, int deck) {
    if (key == model_->matchKey && deck == matchDeck_) return;
    model_->matchKey = key;
    matchDeck_ = deck;
    if (view_.kind == "keys") refreshView();   // the list of keys, or the tracks that match
    else table_->viewport()->update();
}

void BrowserPage::sortBy(int column) {
    if (column == 0) return;
    sort_ = {column, sort_.first == column ? !sort_.second : false};
    table_->horizontalHeader()->setSortIndicator(column, sort_.second ? Qt::DescendingOrder : Qt::AscendingOrder);
    refreshView();
}

void BrowserPage::tapped(int row) {
    // A playlist opens with a double tap (or one, as set), so a scroll that starts on one never opens it.
    const double t = now();
    const bool second = lastTap_ && lastTap_->first == row && t - lastTap_->second < kDoubleTap;
    lastTap_ = {row, t};
    if (openOn_ == "single" || second) {
        lastTap_.reset();
        openItem(row);
    }
}

void BrowserPage::openItem(int row) {
    if (row < 0 || row >= int(categories_->items.size())) return;
    const Category item = categories_->items[size_t(row)];
    navigate({view_.kind == "sources" ? QStringLiteral("playlists") : view_.kind, item.id}, view_.kind == QLatin1String("keys") ? item.name : item.name.toUpper());   // "Bbm", not "BBM"
}

void BrowserPage::backTo(int level) {
    if (level < 0 || level >= int(trail_.size())) return;
    const auto [title, view] = trail_[size_t(level)];
    trail_.resize(size_t(level));
    view_ = view;
    title_ = title;
    table_->clearSelection();
    setHeading();
    refreshView();
}

bool BrowserPage::goBack() {
    if (!search_->text().isEmpty()) { search_->clear(); return true; }
    if (trail_.empty()) return false;
    backTo(int(trail_.size()) - 1);
    return true;
}

int BrowserPage::step(int delta) {
    QWidget *shown = stack_->currentWidget();
    int count = 0, current = -1;
    if (shown == table_) {
        count = model_->rowCount();
        const auto rows = table_->selectionModel()->selectedRows();
        current = rows.isEmpty() ? -1 : rows[0].row();
    } else {
        count = categories_->rowCount();
        current = list_->currentIndex().isValid() ? list_->currentIndex().row() : -1;
    }
    if (!count) return -1;
    const int target = std::clamp((current >= 0 ? current : (delta > 0 ? -1 : count)) + delta, 0, count - 1);
    if (shown == table_) {
        table_->selectRow(target);
        table_->scrollTo(model_->index(target, 1), QAbstractItemView::EnsureVisible);
    } else {
        list_->setCurrentIndex(categories_->index(target));
        list_->scrollTo(categories_->index(target), QAbstractItemView::EnsureVisible);
    }
    return target;
}

bool BrowserPage::enter() {
    if (stack_->currentWidget() != list_) return false;
    if (!list_->currentIndex().isValid()) {   // nothing picked yet: the push picks the first, and a second opens it
        if (!categories_->rowCount()) return false;
        step(1);
        return true;
    }
    openItem(list_->currentIndex().row());
    return true;
}

bool BrowserPage::showsList() const { return stack_->currentWidget() == list_; }

void BrowserPage::focusForKnob() { (stack_->currentWidget() == list_ ? static_cast<QWidget *>(list_) : table_)->setFocus(); }

void BrowserPage::focusSearch() {
    search_->setFocus();
    if (keyboardMode_ == "windows") touch::showWindowsKeyboard();
    else keyboard_->show();
}

bool BrowserPage::keyboardShown() const { return keyboard_->isVisible(); }
void BrowserPage::hideKeyboard() { keyboard_->hide(); }

void BrowserPage::toggleKeyboard() {
    if (keyboardMode_ == "windows") {
        search_->setFocus();
        touch::showWindowsKeyboard();
        return;
    }
    keyboard_->setVisible(!keyboard_->isVisible());
}

std::optional<DjayTrack> BrowserPage::selectedTrack() const {
    if (stack_->currentWidget() != table_) return std::nullopt;
    const auto rows = table_->selectionModel()->selectedRows();
    if (rows.isEmpty() || rows[0].row() >= int(model_->tracks.size())) return std::nullopt;
    return model_->tracks[size_t(rows[0].row())];
}

void BrowserPage::selectionChanged() {
    loadBar_->setTrack(selectedTrack());
    syncDeckButtons();
}

void BrowserPage::syncDeckButtons() {
    // A deck that can't take the track stays pressable: on a touch screen, pressing it is how the reason is seen.
    const auto t = selectedTrack();
    for (int idx = 0; idx < 4; ++idx) {
        const QString why = lockedBecause(idx);
        deckButtons_[size_t(idx)]->setEnabled(t.has_value());
        deckButtons_[size_t(idx)]->setLocked(!why.isEmpty() || (t && t->path.isEmpty()));
        deckButtons_[size_t(idx)]->setToolTip(why);
    }
}

QString BrowserPage::lockedBecause(int deck) const {
    if (!unavailable_.isEmpty()) return unavailable_;
    if (playing_.count(deck)) return QStringLiteral("Deck %1 is playing").arg(deck + 1);
    return {};
}

void BrowserPage::load(int deck) {
    const auto track = selectedTrack();
    const QString why = deck >= 0 ? lockedBecause(deck) : unavailable_;
    if (!track) message_->setText(QStringLiteral("Tap a track first."));
    else if (!why.isEmpty()) message_->setText(why);
    else emit loadRequested(*track, deck);
}

void BrowserPage::setDecks(const std::map<int, QString> &loaded, const QString &unavailable, const std::vector<int> &order,
                           const std::set<int> &playing) {
    std::map<QString, std::vector<int>> index;
    for (const auto &[deck, id] : loaded) if (!id.isEmpty()) index[id].push_back(deck + 1);
    if (index != model_->loaded) {
        model_->loaded = index;
        table_->viewport()->update();
    }
    if (!order.empty() && order != deckOrder_) {   // the buttons in the order the decks are on screen; others put away
        deckOrder_ = order;
        for (QAbstractButton *b : deckButtons_) { deckRow_->removeWidget(b); b->hide(); }
        for (int idx : order) { deckRow_->addWidget(deckButtons_[size_t(idx)]); deckButtons_[size_t(idx)]->show(); }
    }
    if (unavailable != unavailable_ || playing != playing_) {
        unavailable_ = unavailable;
        playing_ = playing;
        syncDeckButtons();
    }
}

void BrowserPage::showLoadStatus(const QString &text) { message_->setText(text); }

}  // namespace wave
