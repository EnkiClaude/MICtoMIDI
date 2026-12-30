#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace m2m
{

/** A MIDI event produced by the analysis engines.
    sampleOffset is relative to the start of the audio block that produced it.

    PitchBend (Melody mode, optional): `bend` holds the 14-bit value
    (0..16383, bendCentre = no bend); note and velocity are 0. Code that only
    cares about notes must test for NoteOn/NoteOff explicitly (isNote()),
    never treat "not NoteOn" as a NoteOff. */
struct MidiEvent
{
    enum class Type : std::uint8_t { NoteOn, NoteOff, PitchBend };

    static constexpr std::uint16_t bendCentre = 8192;
    static constexpr std::uint16_t bendMax    = 16383;

    Type          type         = Type::NoteOn;
    std::uint8_t  channel      = 1;   // 1..16
    std::uint8_t  note         = 60;  // 0..127
    std::uint8_t  velocity     = 100; // 1..127 for NoteOn, 0 for NoteOff
    std::int32_t  sampleOffset = 0;
    std::uint16_t bend         = bendCentre; // PitchBend only

    bool isNote() const noexcept { return type == Type::NoteOn || type == Type::NoteOff; }

    static constexpr MidiEvent pitchBend (int channel, int value, std::int32_t offset) noexcept
    {
        MidiEvent e;
        e.type = Type::PitchBend;
        e.channel = static_cast<std::uint8_t> (channel < 1 ? 1 : (channel > 16 ? 16 : channel));
        e.note = 0;
        e.velocity = 0;
        e.sampleOffset = offset;
        e.bend = static_cast<std::uint16_t> (value < 0 ? 0 : (value > bendMax ? bendMax : value));
        return e;
    }

    bool operator== (const MidiEvent&) const = default;
};

/** Fixed-capacity event list. Storage is allocated in reserve() (call from
    prepare, never from the audio thread); push() never allocates. */
class MidiEventBuffer
{
public:
    void reserve (std::size_t capacity) { storage.resize (capacity); used = 0; }

    /** Returns false (and drops the event) if the buffer is full. */
    bool push (const MidiEvent& e) noexcept
    {
        if (used >= storage.size())
            return false;
        storage[used++] = e;
        return true;
    }

    void clear() noexcept { used = 0; }

    std::size_t size() const noexcept     { return used; }
    std::size_t capacity() const noexcept { return storage.size(); }
    bool empty() const noexcept           { return used == 0; }

    const MidiEvent& operator[] (std::size_t i) const noexcept { return storage[i]; }
    const MidiEvent* begin() const noexcept { return storage.data(); }
    const MidiEvent* end() const noexcept   { return storage.data() + used; }

private:
    std::vector<MidiEvent> storage;
    std::size_t used = 0;
};

/** "C4" style note name (MIDI 60 = C4). UI/diagnostics only: allocates. */
std::string noteName (int midiNote);

} // namespace m2m
