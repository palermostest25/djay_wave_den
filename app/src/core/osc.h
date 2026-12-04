// djay Pro's OSC output (Settings › OSC, PRO): every packet a bundle of messages whose values are float32s
// or strings. ``parse`` reads a packet (bundles nested or not; anything damaged is dropped, never a crash);
// ``Decks`` keeps what the messages say about djay's four decks and its mixer. Addresses and behaviour as
// measured in research/FINDINGS.md: a fast stream (about 50 a second) of each deck's time, bar, beat, phase
// and level, and events only when something changes (song, playing, tempo, key, loop, song section).
#pragma once

#include <QByteArray>
#include <QString>
#include <QVariant>

#include <array>
#include <vector>

namespace wave::osc {

struct Message {
    QString address;
    QString types;               // OSC's type tags, without the comma
    std::vector<QVariant> args;  // double for f/d/i/h, QString for s, bool for T/F, QByteArray for b
    double number(int i = 0, double fallback = 0) const;
    QString text(int i = 0) const;
};

std::vector<Message> parse(const QByteArray &packet);
QByteArray encode(const Message &message);                   // one message (tests, the demo feed)
QByteArray bundle(const std::vector<Message> &messages);    // a bundle of them, as djay sends

// One deck as djay reports it. Values djay hasn't sent yet keep their defaults; ``seen`` says which came.
struct Deck {
    // The song (sent when one loads; "loaded" goes 0, then 1 once it is ready)
    QString title, artist, album, genre;
    double duration = 0, songBpm = 0;
    int songKey = -1;            // djay's key index, 0-23
    bool loaded = false;
    // Playback
    bool playing = false;
    double bpm = 0;              // the tempo now (fader, sync)
    int key = -1;                // the key now (key shift, key lock)
    QString segment, upcoming;   // djay's song structure: Intro, Buildup, Drop, Breakdown, Outro...
    double time = 0;             // seconds into the track (follows tempo; jumps when a loop wraps)
    double bar = 0, beat = 0, phase = 0, barPhase = 0;
    double timeAt = -1;          // wave::now() when ``time`` came, -1 before it ever has
    // Loop
    double loopIn = 0, loopOut = -1;
    bool loopActive = false;
    QString loopBeats;
    // Mixer
    double meterDb = -300, lineFader = -1, eqLow = 0, eqMid = 0, eqHigh = 0, filter = 0;

    // With the bridge driving the position, the time OSC's bar and beat belong to (-1: ``time`` itself).
    double gridTime = -1;

    bool seenSong = false;       // any song/... message: Wave knows what is loaded
    uint64_t song = 0;           // bumped whenever the song changes (a new load, a new title)
};

struct Mixer { double crossfader = 0; bool seen = false; };

class Decks {
public:
    enum Change : unsigned { None = 0, Song = 1, Transport = 2, Position = 4, Loop = 8, Info = 16, Level = 32 };
    // What the message changed (a mask of Change), for deck ``*deck`` (0-3) where it is a deck's.
    unsigned apply(const Message &m, double now, int *deck = nullptr);
    const Deck &deck(int i) const { return decks_[size_t(i)]; }
    Deck &deck(int i) { return decks_[size_t(i)]; }
    const Mixer &mixer() const { return mixer_; }
    double lastPacket = -1;      // wave::now() of the last message, -1 before any

private:
    std::array<Deck, 4> decks_;
    Mixer mixer_;
    uint64_t songs_ = 0;
};

// djay's key index as the key's name: 0-11 the major keys from C, 12-23 the minor keys from C minor.
// ``ok`` false when the index is outside 0-23.
QString keyName(int index, bool *ok = nullptr);

}  // namespace wave::osc
