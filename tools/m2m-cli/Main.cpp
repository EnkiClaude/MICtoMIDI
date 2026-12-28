// m2m-cli: offline WAV -> MIDI + metrics, synthetic scenario generation and
// the metric regression gate. See docs/m2m-cli.md.

#include "EngineFactory.h"

#include "m2m/test/EngineRunner.h"
#include "m2m/test/Metrics.h"
#include "m2m/test/MidiFile.h"
#include "m2m/test/Report.h"
#include "m2m/test/Scenarios.h"
#include "m2m/test/Take.h"
#include "m2m/test/WavIO.h"

#include "m2m/beatbox/BeatboxEngine.h"
#include "m2m/melody/KeyDetector.h"
#include "m2m/melody/MelodyEngine.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace m2m::test;

namespace
{
    constexpr const char* kVersion = "0.1.0";

    enum ExitCode
    {
        kOk = 0,
        kIoError = 1,           // file could not be read/written/parsed
        kUsage = 2,             // bad command line
        kNoEngine = 3,          // mode's engine not in this build
        kRegression = 4,        // baseline gate failed
        kMismatch = 5,          // take replay differs from the detected MIDI (--expect-identical)
        kKeyMismatch = 6,       // key: detected key differs from --expect-key
    };

    //==========================================================================
    struct Args
    {
        std::vector<std::string> positional;
        std::map<std::string, std::string> options;
        std::set<std::string> flags;
        std::vector<std::pair<std::string, std::string>> sets; // --set key=value (repeatable, in order)

        std::string get (const std::string& key, const std::string& fallback = {}) const
        {
            const auto it = options.find (key);
            return it == options.end() ? fallback : it->second;
        }
        bool has (const std::string& key) const { return options.count (key) > 0; }
    };

    const std::set<std::string> kValueOptions {
        "--mode", "--truth", "--out", "--report", "--block", "--tolerance-ms",
        "--scenarios", "--baseline", "--write-baseline", "--sample-rate", "--format", "--max-bend-rms-cents",
        "--expect-key", "--blocks", "--repeat", "--configs",
    };
    const std::set<std::string> kFlags { "--help", "-h", "--quiet", "--dump-hits", "--verbose", "-v",
                                         "--expect-identical", "--write-truth", "--force" };

    // Shorthands for --set (melody).
    const std::map<std::string, std::string> kSetAliases {
        { "--detector", "detector" }, { "--min-hz", "minHz" }, { "--max-hz", "maxHz" },
    };

    bool parseArgs (int argc, char** argv, int first, Args& out, std::string& error)
    {
        for (int i = first; i < argc; ++i)
        {
            const std::string a = argv[i];
            if (kFlags.count (a) > 0)
            {
                out.flags.insert (a);
            }
            else if (a == "--set")
            {
                if (i + 1 >= argc)
                {
                    error = "option --set needs key=value";
                    return false;
                }
                const std::string kv = argv[++i];
                const auto eq = kv.find ('=');
                if (eq == std::string::npos || eq == 0)
                {
                    error = "option --set needs key=value, got '" + kv + "'";
                    return false;
                }
                out.sets.emplace_back (kv.substr (0, eq), kv.substr (eq + 1));
            }
            else if (kSetAliases.count (a) > 0)
            {
                if (i + 1 >= argc)
                {
                    error = "option " + a + " needs a value";
                    return false;
                }
                out.sets.emplace_back (kSetAliases.at (a), argv[++i]);
            }
            else if (kValueOptions.count (a) > 0)
            {
                if (i + 1 >= argc)
                {
                    error = "option " + a + " needs a value";
                    return false;
                }
                out.options[a] = argv[++i];
            }
            else if (a.size() > 1 && a[0] == '-')
            {
                error = "unknown option " + a;
                return false;
            }
            else
            {
                out.positional.push_back (a);
            }
        }
        return true;
    }

    bool parseInt (const std::string& s, int& out)
    {
        char* end = nullptr;
        const long v = std::strtol (s.c_str(), &end, 10);
        if (s.empty() || *end != '\0' || v <= 0 || v > (1 << 24))
            return false;
        out = static_cast<int> (v);
        return true;
    }

    bool parsePositive (const std::string& s, double& out)
    {
        char* end = nullptr;
        const double v = std::strtod (s.c_str(), &end);
        if (s.empty() || *end != '\0' || ! (v > 0.0) || ! std::isfinite (v))
            return false;
        out = v;
        return true;
    }

    std::vector<std::string> split (const std::string& s, char sep)
    {
        std::vector<std::string> parts;
        std::string cur;
        for (const char c : s)
        {
            if (c == sep)
            {
                if (! cur.empty())
                    parts.push_back (cur);
                cur.clear();
            }
            else
            {
                cur += c;
            }
        }
        if (! cur.empty())
            parts.push_back (cur);
        return parts;
    }

    void printUsage()
    {
        std::printf (
            "m2m-cli %s - MICtoMIDI offline test tool\n"
            "\n"
            "Usage:\n"
            "  m2m-cli run --mode <trigger|melody|beatbox> <in.wav> [--truth t.json] [--out out.mid]\n"
            "              [--report r.json] [--block N] [--tolerance-ms T] [engine options]\n"
            "  m2m-cli gen <scenario|all|all-melody|all-beatbox|all-trigger> --out <dir>\n"
            "              [--sample-rate SR] [--format float32|pcm16]\n"
            "  m2m-cli scenarios\n"
            "  m2m-cli eval --mode <mode> [--scenarios a,b,c|all|all-melody|all-beatbox|all-trigger]\n"
            "              [--report r.json] [--baseline b.json] [--write-baseline b.json]\n"
            "              [--block N] [--tolerance-ms T] [--sample-rate SR] [--max-bend-rms-cents C]\n"
            "              [engine options]\n"
            "  m2m-cli settings --mode <melody|beatbox>      (list the --set keys)\n"
            "  m2m-cli take <take-folder> [--report r.json] [--expect-identical]\n"
            "              [--write-truth [--force]] [--tolerance-ms T] [--block N]\n"
            "              replay a recorded take (Record take button) with its settings\n"
            "  m2m-cli corpus <dir> [--baseline b.json | --write-baseline b.json]\n"
            "              [--report r.json] [--tolerance-ms T]\n"
            "              score every take folder with a truth.json (regression gate)\n"
            "  m2m-cli key <in.wav|scenario> [--expect-key \"A minor\"] [--report r.json]\n"
            "              [--block N] [--sample-rate SR] [engine options]\n"
            "              key detection (Listen for key): suggested key, runner-up,\n"
            "              confidence and the notes sung (passive: notes unchanged)\n"
            "  m2m-cli bench [--configs melody-free,melody-lock,melody-lock-bend,beatbox]\n"
            "              [--blocks 64,128,512] [--repeat N] [--scenarios ...] [--report r.json]\n"
            "              CPU per block on every scenario of the mode (wall clock) and a\n"
            "              hash of the output (events, telemetry) to check optimisations\n"
            "\n"
            "Engine options (run, eval):\n"
            "  --set key=value   override an engine parameter (repeatable)\n"
            "  --detector yin|mpm, --min-hz HZ, --max-hz HZ   melody shorthands for --set\n"
            "  --dump-hits       beatbox: print every detected onset (time, class, score,\n"
            "                    accepted, features); -v/--verbose is an alias\n"
            "\n"
            "Exit codes: 0 ok, 1 I/O error, 2 usage error, 3 engine not available,\n"
            "            4 metric regression against --baseline,\n"
            "            5 take replay differs from the detected MIDI (--expect-identical),\n"
            "            6 detected key differs from --expect-key.\n",
            kVersion);
    }

    //==========================================================================
    struct Common
    {
        std::string mode;
        int blockSize = 256;
        double toleranceMs = 50.0;
        double sampleRate = 48000.0;
        m2m::cli::EngineSettings settings;
        bool dumpHits = false;
    };

    bool parseCommon (const Args& args, Common& c, bool needMode)
    {
        c.mode = args.get ("--mode");
        if (needMode && c.mode.empty())
        {
            std::fprintf (stderr, "error: --mode is required\n");
            return false;
        }
        if (! c.mode.empty() && ! m2m::cli::isKnownMode (c.mode))
        {
            std::fprintf (stderr, "error: unknown mode '%s' (expected trigger, melody or beatbox)\n", c.mode.c_str());
            return false;
        }
        if (args.has ("--block") && ! parseInt (args.get ("--block"), c.blockSize))
        {
            std::fprintf (stderr, "error: --block needs a positive integer\n");
            return false;
        }
        if (args.has ("--tolerance-ms") && ! parsePositive (args.get ("--tolerance-ms"), c.toleranceMs))
        {
            std::fprintf (stderr, "error: --tolerance-ms needs a positive number\n");
            return false;
        }
        if (args.has ("--sample-rate") && ! parsePositive (args.get ("--sample-rate"), c.sampleRate))
        {
            std::fprintf (stderr, "error: --sample-rate needs a positive number\n");
            return false;
        }
        c.settings.values = args.sets;
        c.dumpHits = args.flags.count ("--dump-hits") > 0 || args.flags.count ("--verbose") > 0
                  || args.flags.count ("-v") > 0;
        return true;
    }

    /** Creates the engine; prints an error and sets rc on failure. */
    std::unique_ptr<m2m::IEngine> engineOrComplain (const Common& c, int& rc)
    {
        std::string err;
        auto e = m2m::cli::makeEngine (c.mode, c.settings, err);
        if (e == nullptr)
        {
            if (! err.empty())
            {
                std::fprintf (stderr, "error: %s\n", err.c_str());
                rc = kUsage;
            }
            else
            {
                std::fprintf (stderr, "error: '%s' engine not available in this build\n", c.mode.c_str());
                rc = kNoEngine;
            }
        }
        return e;
    }

    //==========================================================================
    // Beatbox hit dump (--dump-hits)

    /** Collects every HitInfo of a BeatboxEngine during a run (drained after
        each block so the engine's 64-entry FIFO never overflows). */
    struct HitLog
    {
        std::vector<m2m::HitInfo> hits;

        void attach (m2m::IEngine& engine, RunOptions& ro)
        {
            auto* bb = dynamic_cast<m2m::BeatboxEngine*> (&engine);
            if (bb == nullptr)
                return;
            ro.afterBlock = [this, bb] (std::int64_t)
            {
                m2m::HitInfo buf[64];
                int n = 0;
                while ((n = bb->getRecentHits (buf, 64)) > 0)
                    hits.insert (hits.end(), buf, buf + n);
            };
        }
    };

    void printHits (const HitLog& log, double sampleRate, const std::vector<TruthNote>* truth, double toleranceMs)
    {
        std::printf ("  %zu onsets:\n", log.hits.size());
        std::printf ("    %9s %7s %-10s %5s %3s %3s %-12s", "onset s", "emit ms", "class", "score", "acc", "vel", "truth");
        for (int f = 0; f < m2m::numFeatures; ++f)
            std::printf (" %8.8s", m2m::featureName (static_cast<m2m::Feature> (f)));
        std::printf ("\n");
        std::vector<bool> used (truth != nullptr ? truth->size() : 0, false);
        for (const auto& h : log.hits)
        {
            const double t = static_cast<double> (h.onsetSample) / sampleRate;
            std::string tr = "-";
            if (truth != nullptr)
            {
                // nearest truth hit within the tolerance
                double best = toleranceMs / 1000.0;
                int bi = -1;
                for (std::size_t i = 0; i < truth->size(); ++i)
                {
                    const double d = std::abs ((*truth)[i].onsetSec - t);
                    if (d <= best)
                    {
                        best = d;
                        bi = static_cast<int> (i);
                    }
                }
                if (bi >= 0)
                {
                    const auto& tn = (*truth)[static_cast<std::size_t> (bi)];
                    used[static_cast<std::size_t> (bi)] = true;
                    char b[48];
                    std::snprintf (b, sizeof (b), "%d %+.1fms", tn.midiNote, 1000.0 * (t - tn.onsetSec));
                    tr = b;
                }
                else
                    tr = "spurious";
            }
            std::printf ("    %9.4f %7.1f %-10s %5.2f %3s %3d %-12s", t,
                         1000.0 * static_cast<double> (h.emitSample - h.onsetSample) / sampleRate,
                         m2m::drumClassName (h.cls), static_cast<double> (h.score),
                         h.calibration ? "cal" : (h.accepted ? "yes" : "no"), h.velocity, tr.c_str());
            for (int f = 0; f < m2m::numFeatures; ++f)
                std::printf (" %8.3f", static_cast<double> (h.features[f]));
            std::printf ("\n");
        }
        if (truth != nullptr)
            for (std::size_t i = 0; i < truth->size(); ++i)
                if (! used[i])
                    std::printf ("    MISSED ONSET: truth %d at %.4f s (no onset detected within %.0f ms)\n",
                                 (*truth)[i].midiNote, (*truth)[i].onsetSec, toleranceMs);
    }

    /** Pitch-bend message counts (melody with bend=on): total, mean per
        second and the most in any 1 s window; and the RMS of the bend (cents,
        time-weighted over the time a note sounds; `range` = bend range). */
    struct PitchBendStats
    {
        int count = 0;
        double perSecond = 0.0;
        int peakPerSecond = 0;
        double rmsCents = 0.0;
    };

    PitchBendStats pitchBendStats (const std::vector<TimedEvent>& events, double sampleRate, double durationSec,
                                   int range)
    {
        std::vector<std::int64_t> pos;
        double sumSq = 0.0, weight = 0.0, bendCents = 0.0;
        std::int64_t last = 0;
        bool sounding = false;
        for (const auto& e : events)
        {
            if (sounding && e.samplePos > last)
            {
                const auto dt = static_cast<double> (e.samplePos - last);
                sumSq += bendCents * bendCents * dt;
                weight += dt;
            }
            last = e.samplePos;
            if (e.event.type == m2m::MidiEvent::Type::PitchBend)
            {
                pos.push_back (e.samplePos);
                bendCents = (static_cast<double> (e.event.bend) - m2m::MidiEvent::bendCentre) / 8192.0 * 100.0 * range;
            }
            else if (e.event.type == m2m::MidiEvent::Type::NoteOn)
                sounding = true;
            else if (e.event.type == m2m::MidiEvent::Type::NoteOff)
                sounding = false;
        }
        PitchBendStats st;
        st.rmsCents = weight > 0.0 ? std::sqrt (sumSq / weight) : 0.0;
        st.count = static_cast<int> (pos.size());
        st.perSecond = durationSec > 0.0 ? static_cast<double> (pos.size()) / durationSec : 0.0;
        const auto window = static_cast<std::int64_t> (std::llround (sampleRate));
        std::size_t lo = 0;
        for (std::size_t hi = 0; hi < pos.size(); ++hi)
        {
            while (pos[hi] - pos[lo] >= window)
                ++lo;
            st.peakPerSecond = std::max (st.peakPerSecond, static_cast<int> (hi - lo + 1));
        }
        return st;
    }

    std::string fmtMs (double v)
    {
        if (! std::isfinite (v))
            return "-";
        char buf[32];
        std::snprintf (buf, sizeof (buf), "%.1f", v);
        return buf;
    }

    Json onsetOnlyJson (const Metrics& m)
    {
        Json j = Json::object();
        j["precision"] = m.precision;
        j["recall"] = m.recall;
        j["f1"] = m.f1;
        j["meanAbsOnsetErrorMs"] = m.meanAbsOnsetErrorMs;
        return j;
    }

    void printGlideCheck (const Metrics& m)
    {
        if (m.glideChecks == 0)
            return;
        std::printf ("  glide check: %d/%d glides ok, %d passing notes\n", m.glideChecks - m.glideFailures,
                     m.glideChecks, m.glidePassingNotes);
        for (const auto& p : m.glideProblems)
            std::printf ("    %s\n", p.c_str());
    }

    void printMetrics (const Metrics& m, const Metrics& onsetOnly)
    {
        std::printf ("  truth %d, detected %d, matched %d (tolerance %.0f ms)\n",
                     m.numTruth, m.numDetected, m.truePositives, m.onsetToleranceMs);
        std::printf ("  precision %.3f  recall %.3f  F1 %.3f   (onset-only F1 %.3f)\n",
                     m.precision, m.recall, m.f1, onsetOnly.f1);
        std::printf ("  onset error: mean |e| %s ms, max |e| %s ms, mean signed (latency) %s ms\n",
                     fmtMs (m.meanAbsOnsetErrorMs).c_str(), fmtMs (m.maxAbsOnsetErrorMs).c_str(),
                     fmtMs (m.meanSignedOnsetErrorMs).c_str());
        std::printf ("  offset error: mean |e| %s ms over %d notes\n", fmtMs (m.meanAbsOffsetErrorMs).c_str(), m.offsetPairs);
        std::printf ("  false triggers %.2f/min (%d), octave errors %d, wrong pitch %d\n",
                     m.falseTriggersPerMinute, m.spuriousDetections, m.octaveErrors, m.wrongPitch);
        printGlideCheck (m);
    }

    void printRunInfo (const RunResult& r)
    {
        std::printf ("  block %d: %d blocks, mean %.2f us, max %.2f us, realtime factor %.5f, latency %d samples\n",
                     r.blockSize, r.numBlocks, r.meanBlockMicros, r.maxBlockMicros, r.realtimeFactor, r.latencySamples);
        if (r.fullBufferBlocks > 0)
            std::printf ("  warning: event buffer full in %d blocks (events may be dropped)\n", r.fullBufferBlocks);
    }

    Json reportHeader (const char* command, const Common& c)
    {
        Json j = Json::object();
        j["tool"] = "m2m-cli";
        j["version"] = kVersion;
        j["command"] = command;
        j["mode"] = c.mode;
        j["blockSize"] = c.blockSize;
        j["toleranceMs"] = c.toleranceMs;
        return j;
    }

    //==========================================================================
    int cmdRun (const Args& args)
    {
        Common c;
        if (! parseCommon (args, c, true))
            return kUsage;
        if (args.positional.size() != 1)
        {
            std::fprintf (stderr, "error: run needs exactly one input WAV file\n");
            return kUsage;
        }

        int erc = kOk;
        auto engine = engineOrComplain (c, erc);
        if (engine == nullptr)
            return erc;

        const std::string inPath = args.positional[0];
        std::string err;
        WavData wav;
        if (! readWav (inPath, wav, err))
        {
            std::fprintf (stderr, "error: %s\n", err.c_str());
            return kIoError;
        }

        std::optional<TruthFile> truth;
        if (args.has ("--truth"))
        {
            TruthFile t;
            if (! readTruthFile (args.get ("--truth"), t, err))
            {
                std::fprintf (stderr, "error: %s\n", err.c_str());
                return kIoError;
            }
            truth = std::move (t);
        }

        const auto mono = mixToMono (wav);
        RunOptions ro;
        ro.blockSize = c.blockSize;
        HitLog hitLog;
        if (c.dumpHits)
            hitLog.attach (*engine, ro);
        const auto result = runEngine (*engine, mono, wav.sampleRate, ro);

        std::printf ("m2m-cli run: mode %s, '%s' (%.0f Hz, %d ch, %d-bit%s, %.2f s)\n",
                     c.mode.c_str(), inPath.c_str(), wav.sampleRate, wav.numChannels, wav.bitsPerSample,
                     wav.isFloat ? " float" : "", result.durationSec());
        printRunInfo (result);
        std::printf ("  engine: %s\n", m2m::cli::describeEngine (c.mode, *engine).c_str());
        if (c.dumpHits)
            printHits (hitLog, wav.sampleRate, truth ? &truth->notes : nullptr, c.toleranceMs);
        std::printf ("  detected %zu notes\n", result.notes.size());
        const std::size_t maxListed = 20;
        for (std::size_t i = 0; i < result.notes.size() && i < maxListed; ++i)
        {
            const auto& n = result.notes[i];
            std::printf ("    %8.3f - %8.3f s  %-4s (%3d) vel %3d ch %d\n", n.onsetSec, n.offsetSec,
                         m2m::noteName (n.midiNote).c_str(), n.midiNote, n.velocity, n.channel);
        }
        if (result.notes.size() > maxListed)
            std::printf ("    ... (%zu more)\n", result.notes.size() - maxListed);

        Json report = reportHeader ("run", c);
        report["input"] = inPath;
        report["engine"] = m2m::cli::describeEngine (c.mode, *engine);
        report["run"] = runInfoToJson (result);
        report["notes"] = notesToJson (result.notes);

        if (truth)
        {
            const double tol = c.toleranceMs / 1000.0;
            const auto m = evaluate (truth->notes, result.notes, result.durationSec(), { tol, true }, truth->glides);
            const auto mo = evaluate (truth->notes, result.notes, result.durationSec(), { tol, false }, truth->glides);
            printMetrics (m, mo);
            report["truth"] = args.get ("--truth");
            report["metrics"] = metricsToJson (m);
            report["onsetOnly"] = onsetOnlyJson (mo);
        }

        int rc = kOk;
        if (args.has ("--out"))
        {
            if (writeMidiFile (args.get ("--out"), result.events, wav.sampleRate, err))
                std::printf ("  wrote %s\n", args.get ("--out").c_str());
            else
            {
                std::fprintf (stderr, "error: %s\n", err.c_str());
                rc = kIoError;
            }
        }
        if (args.has ("--report"))
        {
            if (writeJsonFile (args.get ("--report"), report, err))
                std::printf ("  wrote %s\n", args.get ("--report").c_str());
            else
            {
                std::fprintf (stderr, "error: %s\n", err.c_str());
                rc = kIoError;
            }
        }
        return rc;
    }

    //==========================================================================
    /** Expand a comma-separated list of names and groups. */
    bool resolveScenarios (const std::string& spec, std::vector<std::string>& out)
    {
        for (const auto& item : split (spec, ','))
        {
            std::vector<std::string> names;
            if (item == "all")
                names = scenarioNames();
            else if (item.rfind ("all-", 0) == 0)
            {
                const auto cat = categoryFromName (item.substr (4));
                if (! cat)
                {
                    std::fprintf (stderr, "error: unknown scenario group '%s'\n", item.c_str());
                    return false;
                }
                names = scenarioNames (*cat);
            }
            else if (hasScenario (item))
                names = { item };
            else
            {
                std::fprintf (stderr, "error: unknown scenario '%s' (see 'm2m-cli scenarios')\n", item.c_str());
                return false;
            }

            for (auto& n : names)
                if (std::find (out.begin(), out.end(), n) == out.end())
                    out.push_back (n);
        }
        if (out.empty())
        {
            std::fprintf (stderr, "error: no scenarios selected\n");
            return false;
        }
        return true;
    }

    int cmdSettings (const Args& args)
    {
        const auto mode = args.get ("--mode");
        const auto keys = m2m::cli::settingKeys (mode);
        if (keys.empty())
        {
            std::fprintf (stderr, "error: settings needs --mode melody or --mode beatbox\n");
            return kUsage;
        }
        for (const auto& [k, h] : keys)
            std::printf ("%-24s %s\n", k.c_str(), h.c_str());
        return kOk;
    }

    int cmdScenarios()
    {
        for (const auto& info : scenarioCatalogue())
            std::printf ("%-22s %-8s %s\n", info.name.c_str(), categoryName (info.category), info.description.c_str());
        return kOk;
    }

    int cmdGen (const Args& args)
    {
        Common c;
        if (! parseCommon (args, c, false))
            return kUsage;
        if (args.positional.size() != 1 || ! args.has ("--out"))
        {
            std::fprintf (stderr, "error: usage: m2m-cli gen <scenario|all> --out <dir>\n");
            return kUsage;
        }

        const std::string fmtName = args.get ("--format", "float32");
        if (fmtName != "float32" && fmtName != "pcm16")
        {
            std::fprintf (stderr, "error: --format must be float32 or pcm16\n");
            return kUsage;
        }
        const auto format = fmtName == "pcm16" ? WavFormat::Pcm16 : WavFormat::Float32;

        std::vector<std::string> names;
        if (! resolveScenarios (args.positional[0], names))
            return kUsage;

        const fs::path dir (args.get ("--out"));
        std::error_code ec;
        fs::create_directories (dir, ec);
        if (ec)
        {
            std::fprintf (stderr, "error: cannot create '%s': %s\n", dir.string().c_str(), ec.message().c_str());
            return kIoError;
        }

        for (const auto& name : names)
        {
            const auto sc = makeScenario (name, c.sampleRate);
            std::string err;
            const auto wavPath = (dir / (name + ".wav")).string();
            const auto truthPath = (dir / (name + ".truth.json")).string();
            if (! writeWavMono (wavPath, sc->audio, sc->sampleRate, format, err)
                || ! writeJsonFile (truthPath, truthToJson (*sc), err))
            {
                std::fprintf (stderr, "error: %s\n", err.c_str());
                return kIoError;
            }
            std::printf ("wrote %s (%.2f s, %zu notes) + %s\n", wavPath.c_str(), sc->durationSec(),
                         sc->notes.size(), truthPath.c_str());
        }
        return kOk;
    }

    //==========================================================================
    int cmdEval (const Args& args)
    {
        Common c;
        if (! parseCommon (args, c, true))
            return kUsage;
        if (! args.positional.empty())
        {
            std::fprintf (stderr, "error: eval takes no positional arguments\n");
            return kUsage;
        }

        std::vector<std::string> names;
        if (! resolveScenarios (args.get ("--scenarios", "all-" + c.mode), names))
            return kUsage;

        int erc = kOk;
        const auto probe = engineOrComplain (c, erc);
        if (probe == nullptr)
            return erc;
        const std::string engineDesc = m2m::cli::describeEngine (c.mode, *probe);
        if (! c.settings.empty())
            std::printf ("engine: %s\n", engineDesc.c_str());

        // Bend gate: the pitch-bend RMS (cents, while a note sounds) of every
        // scenario must stay at or below this (e.g. Hold on vibrato).
        double maxBendRms = -1.0;
        if (args.has ("--max-bend-rms-cents") && ! parsePositive (args.get ("--max-bend-rms-cents"), maxBendRms))
        {
            std::fprintf (stderr, "error: --max-bend-rms-cents needs a positive number\n");
            return kUsage;
        }

        std::optional<Baseline> baseline;
        std::string err;
        if (args.has ("--baseline"))
        {
            Baseline b;
            if (! readBaselineFile (args.get ("--baseline"), b, err))
            {
                std::fprintf (stderr, "error: %s\n", err.c_str());
                return kIoError;
            }
            if (! b.mode.empty() && b.mode != c.mode)
            {
                std::fprintf (stderr, "error: baseline is for mode '%s', not '%s'\n", b.mode.c_str(), c.mode.c_str());
                return kUsage;
            }
            if (b.blockSize != c.blockSize)
                std::printf ("note: baseline was written with block size %d, running with %d\n", b.blockSize, c.blockSize);
            if (std::abs (b.toleranceMs - c.toleranceMs) > 1e-9)
                std::printf ("note: baseline was written with tolerance %.1f ms, running with %.1f ms\n", b.toleranceMs, c.toleranceMs);
            baseline = std::move (b);
        }

        const double tol = c.toleranceMs / 1000.0;
        Json report = reportHeader ("eval", c);
        report["sampleRate"] = c.sampleRate;
        report["engine"] = engineDesc;
        Json scenariosJson = Json::array();

        Baseline newBaseline;
        newBaseline.mode = c.mode;
        newBaseline.blockSize = c.blockSize;
        newBaseline.toleranceMs = c.toleranceMs;
        if (baseline)
        {
            newBaseline.tolerance = baseline->tolerance;
            newBaseline.limits = baseline->limits;
        }

        std::vector<std::string> failures;
        std::vector<std::string> bendFailures; // --max-bend-rms-cents
        double sumF1 = 0.0, sumOnsetF1 = 0.0, worstF1 = 1.0;

        std::printf ("%-22s %6s %6s %6s %8s %9s %9s %8s %5s %5s %7s\n", "scenario", "P", "R", "F1", "onsetF1",
                     "onset ms", "latency", "false/m", "oct", "wrong", "cpu %");
        double sumRt = 0.0;
        for (const auto& name : names)
        {
            const auto sc = makeScenario (name, c.sampleRate);
            auto engine = m2m::cli::makeEngine (c.mode, c.settings, err);
            RunOptions ro;
            ro.blockSize = c.blockSize;
            HitLog hitLog;
            if (c.dumpHits)
                hitLog.attach (*engine, ro);
            const auto r = runEngine (*engine, sc->audio, sc->sampleRate, ro);
            const auto m = evaluate (sc->notes, r.notes, sc->durationSec(), { tol, true }, sc->glides);
            const auto mo = evaluate (sc->notes, r.notes, sc->durationSec(), { tol, false }, sc->glides);

            std::printf ("%-22s %6.3f %6.3f %6.3f %8.3f %9s %9s %8.2f %5d %5d %7.3f\n", name.c_str(), m.precision, m.recall,
                         m.f1, mo.f1, fmtMs (m.meanAbsOnsetErrorMs).c_str(), fmtMs (m.meanSignedOnsetErrorMs).c_str(),
                         m.falseTriggersPerMinute, m.octaveErrors, m.wrongPitch, 100.0 * r.realtimeFactor);
            sumRt += r.realtimeFactor;
            const auto* melody = dynamic_cast<const m2m::MelodyEngine*> (engine.get());
            const int bendRange = melody != nullptr ? std::clamp (melody->getParams().pitchBendRange, 1, 24) : 2;
            const auto bendStats = pitchBendStats (r.events, sc->sampleRate, sc->durationSec(), bendRange);
            if (bendStats.count > 0)
                std::printf ("  pitch bends: %d (%.0f/s mean, %d in the busiest second), RMS %.1f ct while a note sounds\n",
                             bendStats.count, bendStats.perSecond, bendStats.peakPerSecond, bendStats.rmsCents);
            if (c.dumpHits)
                printHits (hitLog, sc->sampleRate, &sc->notes, c.toleranceMs);
            printGlideCheck (m);

            sumF1 += m.f1;
            sumOnsetF1 += mo.f1;
            worstF1 = std::min (worstF1, m.f1);

            Json s = Json::object();
            s["name"] = name;
            s["metrics"] = metricsToJson (m);
            s["onsetOnly"] = onsetOnlyJson (mo);
            s["run"] = runInfoToJson (r);
            if (bendStats.count > 0)
            {
                Json bj = Json::object();
                bj["count"] = bendStats.count;
                bj["perSecond"] = bendStats.perSecond;
                bj["peakPerSecond"] = bendStats.peakPerSecond;
                bj["rmsCents"] = bendStats.rmsCents;
                s["pitchBends"] = std::move (bj);
            }
            if (maxBendRms > 0.0 && bendStats.rmsCents > maxBendRms)
            {
                char buf[160];
                std::snprintf (buf, sizeof (buf), "%s: pitch-bend RMS %.1f ct > %.1f ct", name.c_str(),
                               bendStats.rmsCents, maxBendRms);
                bendFailures.push_back (buf);
            }
            scenariosJson.push (std::move (s));

            newBaseline.scenarios[name] = makeBaselineEntry (m, newBaseline.tolerance);
            if (baseline)
                if (const auto it = baseline->scenarios.find (name); it != baseline->scenarios.end())
                    newBaseline.scenarios[name].knownLimitation = it->second.knownLimitation;
            applyLimits (newBaseline.scenarios[name], newBaseline.limits);

            if (baseline)
            {
                const auto it = baseline->scenarios.find (name);
                if (it == baseline->scenarios.end())
                    std::printf ("  note: no baseline entry for '%s'\n", name.c_str());
                else
                    for (auto& f : checkBaseline (name, m, it->second))
                        failures.push_back (std::move (f));
            }
        }

        const double n = static_cast<double> (names.size());
        Json summary = Json::object();
        summary["scenarios"] = names.size();
        summary["meanF1"] = sumF1 / n;
        summary["meanOnsetOnlyF1"] = sumOnsetF1 / n;
        summary["worstF1"] = worstF1;
        report["scenarios"] = std::move (scenariosJson);
        report["summary"] = std::move (summary);
        std::printf ("mean F1 %.3f, mean onset-only F1 %.3f, worst F1 %.3f, mean cpu %.3f %% of one core "
                     "(wall clock, informational)\n", sumF1 / n, sumOnsetF1 / n, worstF1, 100.0 * sumRt / n);
        summary["meanRealtimeFactor"] = sumRt / n;

        if (baseline)
        {
            Json b = Json::object();
            b["path"] = args.get ("--baseline");
            b["passed"] = failures.empty();
            Json f = Json::array();
            for (const auto& s : failures)
                f.push (s);
            b["failures"] = std::move (f);
            report["baseline"] = std::move (b);

            if (failures.empty())
                std::printf ("baseline: PASS (%s)\n", args.get ("--baseline").c_str());
            else
            {
                std::printf ("baseline: FAIL (%s)\n", args.get ("--baseline").c_str());
                for (const auto& s : failures)
                    std::printf ("  REGRESSION %s\n", s.c_str());
            }
        }

        if (maxBendRms > 0.0)
        {
            Json bg = Json::object();
            bg["maxRmsCents"] = maxBendRms;
            bg["passed"] = bendFailures.empty();
            report["bendGate"] = std::move (bg);
            if (bendFailures.empty())
                std::printf ("bend gate: PASS (pitch-bend RMS <= %.1f ct everywhere)\n", maxBendRms);
            else
            {
                std::printf ("bend gate: FAIL\n");
                for (const auto& f : bendFailures)
                    std::printf ("  REGRESSION %s\n", f.c_str());
            }
        }

        int rc = kOk;
        if (args.has ("--report"))
        {
            if (writeJsonFile (args.get ("--report"), report, err))
                std::printf ("wrote %s\n", args.get ("--report").c_str());
            else
            {
                std::fprintf (stderr, "error: %s\n", err.c_str());
                rc = kIoError;
            }
        }
        if (args.has ("--write-baseline"))
        {
            if (writeBaselineFile (args.get ("--write-baseline"), newBaseline, err))
                std::printf ("wrote baseline %s\n", args.get ("--write-baseline").c_str());
            else
            {
                std::fprintf (stderr, "error: %s\n", err.c_str());
                rc = kIoError;
            }
        }

        if (rc != kOk)
            return rc;
        return failures.empty() && bendFailures.empty() ? kOk : kRegression;
    }

    //==========================================================================
    // Takes (Record take button; docs/m2m-cli.md "Takes")

    struct LoadedTake
    {
        TakeInfo info;
        std::vector<float> audio;
    };

    bool loadTake (const std::string& folder, LoadedTake& t, std::string& err)
    {
        if (! readTakeInfo (folder, t.info, err))
            return false;
        WavData wav;
        if (! readWav ((fs::path (folder) / "take.wav").string(), wav, err))
            return false;
        if (std::abs (wav.sampleRate - t.info.sampleRate) > 0.5)
        {
            err = folder + ": take.wav is " + std::to_string (wav.sampleRate) + " Hz but take.json says "
                  + std::to_string (t.info.sampleRate) + " Hz";
            return false;
        }
        t.audio = mixToMono (wav);
        return true;
    }

    std::vector<DetectedNote> replayNotes (const LoadedTake& t, const TakeReplay& r)
    {
        return pairNotes (r.events, t.info.sampleRate, static_cast<std::int64_t> (t.audio.size()));
    }

    void printWarnings (const LoadedTake& t, const TakeReplay& r)
    {
        for (const auto& w : r.warnings)
            std::printf ("  warning: %s\n", w.c_str());
        if (! t.info.unknownParams.empty())
        {
            std::printf ("  warning: take.json has parameters this build does not know (ignored):");
            for (const auto& id : t.info.unknownParams)
                std::printf (" %s", id.c_str());
            std::printf ("\n");
        }
        if (! t.info.missingParams.empty())
        {
            std::printf ("  note: take.json lacks %zu parameter(s), defaults used:", t.info.missingParams.size());
            for (const auto& id : t.info.missingParams)
                std::printf (" %s", id.c_str());
            std::printf ("\n");
        }
    }

    Json eventsDiffJson (const std::vector<std::string>& lines)
    {
        Json a = Json::array();
        for (const auto& l : lines)
            a.push (l);
        return a;
    }

    int cmdTake (const Args& args)
    {
        if (args.positional.size() != 1)
        {
            std::fprintf (stderr, "error: take needs exactly one take folder\n");
            return kUsage;
        }
        Common c;
        if (! parseCommon (args, c, false))
            return kUsage;
        if (! args.sets.empty())
        {
            std::fprintf (stderr, "error: take uses the take's own settings (no --set)\n");
            return kUsage;
        }

        const std::string folder = args.positional[0];
        std::string err;
        LoadedTake t;
        if (! loadTake (folder, t, err))
        {
            std::fprintf (stderr, "error: %s\n", err.c_str());
            return kIoError;
        }
        const auto& info = t.info;
        const int block = args.has ("--block") ? c.blockSize : info.blockSize;
        const auto replay = replayTake (info, t.audio, block);

        std::printf ("m2m-cli take: '%s'\n", folder.c_str());
        std::printf ("  %s %s (%s), mode %s%s, %.0f Hz, block %d, %.2f s, latency %d samples (replay %d)\n",
                     "MICtoMIDI", info.appVersion.c_str(), info.pluginFormat.c_str(), info.mode.c_str(),
                     info.modeAtStop != info.mode ? (" -> " + info.modeAtStop).c_str() : "", info.sampleRate,
                     info.blockSize, static_cast<double> (t.audio.size()) / info.sampleRate, info.latencySamples,
                     replay.latencySamples);
        if (! info.notes.empty())
            std::printf ("  notes: %s\n", info.notes.c_str());
        if (! info.paramChanges.empty())
            std::printf ("  %zu parameter change(s) during the take (replayed at their positions)\n",
                         info.paramChanges.size());
        printWarnings (t, replay);

        Json report = Json::object();
        report["tool"] = "m2m-cli";
        report["version"] = kVersion;
        report["command"] = "take";
        report["folder"] = folder;
        report["mode"] = info.mode;
        report["sampleRate"] = info.sampleRate;
        report["blockSize"] = block;
        Json warn = Json::array();
        for (const auto& w : replay.warnings)
            warn.push (w);
        report["warnings"] = std::move (warn);

        int rc = kOk;
        const auto replayMid = (fs::path (folder) / "replay.mid").string();
        if (writeMidiFile (replayMid, replay.events, info.sampleRate, err))
            std::printf ("  wrote %s (%zu events)\n", replayMid.c_str(), replay.events.size());
        else
        {
            std::fprintf (stderr, "error: %s\n", err.c_str());
            rc = kIoError;
        }

        // --- replay vs. what the plugin sent ---------------------------------
        std::vector<TimedEvent> detected;
        bool identical = true;
        bool haveDetected = false;
        const auto csvPath = (fs::path (folder) / "detected_events.csv").string();
        const auto midPath = (fs::path (folder) / "detected.mid").string();
        if (fs::exists (csvPath))
        {
            if (! readTakeEventsCsv (csvPath, detected, err))
            {
                std::fprintf (stderr, "error: %s\n", err.c_str());
                return kIoError;
            }
            haveDetected = true;
            const auto diff = diffEvents (detected, replay.events, info.sampleRate, 0);
            identical = diff.empty();
            std::printf ("  replay vs detected_events.csv (sample-exact): %s (%zu detected, %zu replayed)\n",
                         identical ? "IDENTICAL" : "DIFFERENT", detected.size(), replay.events.size());
            for (const auto& l : diff)
                std::printf ("    %s\n", l.c_str());
            report["identicalSampleExact"] = identical;
            report["diffSampleExact"] = eventsDiffJson (diff);
        }
        if (fs::exists (midPath))
        {
            MidiFileContents mf;
            if (! readMidiFile (midPath, mf, err))
            {
                std::fprintf (stderr, "error: %s\n", err.c_str());
                return kIoError;
            }
            std::vector<TimedEvent> fromMid;
            for (const auto& e : mf.events)
            {
                TimedEvent te;
                te.samplePos = static_cast<std::int64_t> (std::llround (e.timeSec * info.sampleRate));
                te.event = e.event;
                fromMid.push_back (te);
            }
            // The MIDI file stores ticks (960 ppq at 120 bpm, ~0.52 ms): allow one tick.
            const auto tick = static_cast<std::int64_t> (std::ceil (info.sampleRate * 60.0 / (120.0 * 960.0))) + 1;
            const auto diff = diffEvents (fromMid, replay.events, info.sampleRate, tick);
            std::printf ("  replay vs detected.mid (within one MIDI tick): %s\n", diff.empty() ? "IDENTICAL" : "DIFFERENT");
            for (const auto& l : diff)
                std::printf ("    %s\n", l.c_str());
            identical = identical && diff.empty();
            report["identicalMidiFile"] = diff.empty();
            report["diffMidiFile"] = eventsDiffJson (diff);
            if (! haveDetected)
            {
                detected = fromMid;
                haveDetected = true;
            }
        }
        if (! haveDetected)
        {
            std::printf ("  no detected_events.csv / detected.mid: nothing to compare\n");
            identical = false;
        }
        report["identical"] = identical;

        const auto notes = replayNotes (t, replay);
        report["notes"] = notesToJson (notes);
        std::printf ("  replay: %zu notes\n", notes.size());

        // --- truth ------------------------------------------------------------
        const auto truthPath = (fs::path (folder) / "truth.json").string();
        if (args.flags.count ("--write-truth") > 0)
        {
            if (fs::exists (truthPath) && args.flags.count ("--force") == 0)
            {
                std::fprintf (stderr, "error: %s exists (use --force to overwrite your corrections)\n", truthPath.c_str());
                return kUsage;
            }
            if (! haveDetected)
            {
                std::fprintf (stderr, "error: no detected MIDI to pre-fill truth.json from\n");
                return kIoError;
            }
            if (! writeTruthFile (truthPath, truthFromDetected (info, detected), err))
            {
                std::fprintf (stderr, "error: %s\n", err.c_str());
                return kIoError;
            }
            std::printf ("  wrote %s (pre-filled from the detected MIDI: correct it by hand)\n", truthPath.c_str());
        }
        else if (fs::exists (truthPath))
        {
            TruthFile truth;
            if (! readTruthFile (truthPath, truth, err))
            {
                std::fprintf (stderr, "error: %s\n", err.c_str());
                return kIoError;
            }
            const double dur = static_cast<double> (t.audio.size()) / info.sampleRate;
            const double tol = c.toleranceMs / 1000.0;
            const auto m = evaluate (truth.notes, notes, dur, { tol, true }, truth.glides);
            const auto mo = evaluate (truth.notes, notes, dur, { tol, false }, truth.glides);
            std::printf ("  scored against truth.json:\n");
            printMetrics (m, mo);
            report["truth"] = truthPath;
            report["metrics"] = metricsToJson (m);
            report["onsetOnly"] = onsetOnlyJson (mo);
        }

        if (args.has ("--report"))
        {
            if (writeJsonFile (args.get ("--report"), report, err))
                std::printf ("  wrote %s\n", args.get ("--report").c_str());
            else
            {
                std::fprintf (stderr, "error: %s\n", err.c_str());
                rc = kIoError;
            }
        }
        if (rc != kOk)
            return rc;
        if (args.flags.count ("--expect-identical") > 0 && ! identical)
        {
            std::printf ("  FAIL: the replay does not reproduce the detected MIDI (--expect-identical)\n");
            return kMismatch;
        }
        return kOk;
    }

    int cmdCorpus (const Args& args)
    {
        if (args.positional.size() != 1)
        {
            std::fprintf (stderr, "error: corpus needs exactly one directory\n");
            return kUsage;
        }
        Common c;
        if (! parseCommon (args, c, false))
            return kUsage;
        if (args.has ("--baseline") && args.has ("--write-baseline"))
            std::printf ("note: --baseline and --write-baseline together: gating against the old baseline, then writing the new one\n");

        const fs::path dir (args.positional[0]);
        std::error_code ec;
        if (! fs::is_directory (dir, ec))
        {
            std::fprintf (stderr, "error: '%s' is not a directory\n", dir.string().c_str());
            return kIoError;
        }
        std::vector<fs::path> takes;
        for (const auto& entry : fs::directory_iterator (dir, ec))
            if (entry.is_directory() && fs::exists (entry.path() / "take.json") && fs::exists (entry.path() / "truth.json"))
                takes.push_back (entry.path());
        std::sort (takes.begin(), takes.end());

        std::string err;
        std::optional<Baseline> baseline;
        if (args.has ("--baseline"))
        {
            Baseline b;
            if (! readBaselineFile (args.get ("--baseline"), b, err))
            {
                std::fprintf (stderr, "error: %s\n", err.c_str());
                return kIoError;
            }
            if (std::abs (b.toleranceMs - c.toleranceMs) > 1e-9 && ! args.has ("--tolerance-ms"))
                c.toleranceMs = b.toleranceMs;
            baseline = std::move (b);
        }

        Baseline newBaseline;
        newBaseline.mode = "corpus";
        newBaseline.blockSize = 0; // each take replays with its own block size
        newBaseline.toleranceMs = c.toleranceMs;
        if (baseline)
        {
            newBaseline.tolerance = baseline->tolerance;
            newBaseline.limits = baseline->limits;
        }

        Json report = Json::object();
        report["tool"] = "m2m-cli";
        report["version"] = kVersion;
        report["command"] = "corpus";
        report["directory"] = dir.string();
        report["toleranceMs"] = c.toleranceMs;
        Json takesJson = Json::array();

        std::printf ("corpus '%s': %zu take(s) with truth.json\n", dir.string().c_str(), takes.size());
        std::printf ("%-36s %-8s %6s %6s %6s %9s %9s %8s %5s %5s\n", "take", "mode", "P", "R", "F1", "onset ms",
                     "latency", "false/m", "oct", "wrong");
        std::vector<std::string> failures;
        const double tol = c.toleranceMs / 1000.0;
        for (const auto& path : takes)
        {
            const auto name = path.filename().string();
            LoadedTake t;
            TruthFile truth;
            if (! loadTake (path.string(), t, err) || ! readTruthFile ((path / "truth.json").string(), truth, err))
            {
                std::fprintf (stderr, "error: %s\n", err.c_str());
                return kIoError;
            }
            const auto r = replayTake (t.info, t.audio);
            const auto notes = replayNotes (t, r);
            const double dur = static_cast<double> (t.audio.size()) / t.info.sampleRate;
            const auto m = evaluate (truth.notes, notes, dur, { tol, true }, truth.glides);
            const auto mo = evaluate (truth.notes, notes, dur, { tol, false }, truth.glides);
            std::printf ("%-36s %-8s %6.3f %6.3f %6.3f %9s %9s %8.2f %5d %5d\n", name.c_str(), t.info.mode.c_str(),
                         m.precision, m.recall, m.f1, fmtMs (m.meanAbsOnsetErrorMs).c_str(),
                         fmtMs (m.meanSignedOnsetErrorMs).c_str(), m.falseTriggersPerMinute, m.octaveErrors, m.wrongPitch);
            for (const auto& w : r.warnings)
                std::printf ("  warning: %s\n", w.c_str());

            Json s = Json::object();
            s["name"] = name;
            s["mode"] = t.info.mode;
            s["metrics"] = metricsToJson (m);
            s["onsetOnly"] = onsetOnlyJson (mo);
            takesJson.push (std::move (s));

            newBaseline.scenarios[name] = makeBaselineEntry (m, newBaseline.tolerance);
            if (baseline)
                if (const auto it = baseline->scenarios.find (name); it != baseline->scenarios.end())
                    newBaseline.scenarios[name].knownLimitation = it->second.knownLimitation;
            applyLimits (newBaseline.scenarios[name], newBaseline.limits);

            if (baseline)
            {
                const auto it = baseline->scenarios.find (name);
                if (it == baseline->scenarios.end())
                    std::printf ("  note: no baseline entry for '%s' (add it with --write-baseline)\n", name.c_str());
                else
                    for (auto& f : checkBaseline (name, m, it->second))
                        failures.push_back (std::move (f));
            }
        }
        if (baseline)
            for (const auto& [name, entry] : baseline->scenarios)
                if (newBaseline.scenarios.count (name) == 0)
                    std::printf ("  note: baseline entry '%s' has no take folder with truth.json\n", name.c_str());

        report["takes"] = std::move (takesJson);
        if (baseline)
        {
            Json b = Json::object();
            b["path"] = args.get ("--baseline");
            b["passed"] = failures.empty();
            Json f = Json::array();
            for (const auto& x : failures)
                f.push (x);
            b["failures"] = std::move (f);
            report["baseline"] = std::move (b);
            if (failures.empty())
                std::printf ("baseline: PASS (%s)\n", args.get ("--baseline").c_str());
            else
            {
                std::printf ("baseline: FAIL (%s)\n", args.get ("--baseline").c_str());
                for (const auto& x : failures)
                    std::printf ("  REGRESSION %s\n", x.c_str());
            }
        }

        int rc = kOk;
        if (args.has ("--report"))
        {
            if (writeJsonFile (args.get ("--report"), report, err))
                std::printf ("wrote %s\n", args.get ("--report").c_str());
            else
            {
                std::fprintf (stderr, "error: %s\n", err.c_str());
                rc = kIoError;
            }
        }
        if (args.has ("--write-baseline"))
        {
            if (writeBaselineFile (args.get ("--write-baseline"), newBaseline, err))
                std::printf ("wrote baseline %s\n", args.get ("--write-baseline").c_str());
            else
            {
                std::fprintf (stderr, "error: %s\n", err.c_str());
                rc = kIoError;
            }
        }
        if (rc != kOk)
            return rc;
        return failures.empty() ? kOk : kRegression;
    }
    //==========================================================================
    // Key detection

    std::string keyName (m2m::Key k)
    {
        return std::string (m2m::KeyDetector::rootName (k.root)) + " " + m2m::KeyDetector::modeName (k.scale);
    }

    /** "A minor", "a min", "F# major", "Bbm"... -> key; false if it does not parse. */
    bool parseKey (const std::string& text, m2m::Key& out)
    {
        std::string t;
        for (const char ch : text)
            if (ch != ' ')
                t += static_cast<char> (std::tolower (static_cast<unsigned char> (ch)));
        if (t.empty())
            return false;
        static const int base[] { 9, 11, 0, 2, 4, 5, 7 }; // a..g
        if (t[0] < 'a' || t[0] > 'g')
            return false;
        int pc = base[t[0] - 'a'];
        std::size_t i = 1;
        if (i < t.size() && (t[i] == '#' || t[i] == 's'))
        {
            ++pc;
            ++i;
        }
        else if (i < t.size() && t[i] == 'b' && t.substr (i) != "b")
        {
            --pc;
            ++i;
        }
        const auto rest = t.substr (i);
        bool minor = false;
        if (rest == "m" || rest == "min" || rest == "minor")
            minor = true;
        else if (! (rest.empty() || rest == "maj" || rest == "major"))
            return false;
        out = { minor ? m2m::Scale::NaturalMinor : m2m::Scale::Major, ((pc % 12) + 12) % 12 };
        return true;
    }

    std::string pitchClassList (std::uint16_t mask)
    {
        std::string s;
        for (int pc = 0; pc < 12; ++pc)
            if ((mask >> pc) & 1u)
                s += (s.empty() ? "" : " ") + std::string (m2m::KeyDetector::rootName (pc));
        return s.empty() ? "-" : s;
    }

    Json keyEstimateJson (const m2m::KeyEstimate& e)
    {
        Json j = Json::object();
        j["valid"] = e.valid;
        j["key"] = keyName (e.key);
        j["correlation"] = e.correlation;
        j["runnerUp"] = keyName (e.runnerUp);
        j["runnerUpCorrelation"] = e.runnerUpCorrelation;
        j["confidence"] = e.confidence;
        j["seconds"] = e.seconds;
        return j;
    }

    //==========================================================================
    // bench: per-block CPU cost of the engines (informational, wall clock).

    struct BenchConfig
    {
        const char* name;
        const char* mode;
        std::vector<std::pair<std::string, std::string>> sets;
    };

    const std::vector<BenchConfig>& benchConfigs()
    {
        static const std::vector<BenchConfig> configs {
            { "melody-free", "melody", {} },
            { "melody-lock", "melody", { { "follow", "lock" } } },
            { "melody-lock-bend", "melody", { { "follow", "lock" }, { "bend", "on" }, { "bendMode", "hold" },
                                              { "bendVibrato", "0.5" } } },
            { "beatbox", "beatbox", {} },
        };
        return configs;
    }

    /** FNV-1a over the bytes of a value (bit patterns, so floats are exact). */
    template <typename T>
    void fnv (std::uint64_t& h, const T& v)
    {
        unsigned char bytes[sizeof (T)];
        std::memcpy (bytes, &v, sizeof (T));
        for (const unsigned char b : bytes)
        {
            h ^= b;
            h *= 1099511628211ull;
        }
    }

    struct BenchRun
    {
        double processSec = 0.0;
        double audioSec = 0.0;
        std::int64_t blocks = 0;
        std::vector<double> blockMicros;
        std::uint64_t hash = 1469598103934665603ull;
    };

    /** Runs a fresh engine over one signal (as eval does); times every
        process() call and hashes the output events (absolute sample
        positions) and the telemetry. */
    void benchOne (m2m::IEngine& engine, const std::vector<float>& audio, double sampleRate, int blockSize,
                   BenchRun& run)
    {
        using Clock = std::chrono::steady_clock;
        engine.prepare (sampleRate, blockSize);
        engine.reset();
        m2m::MidiEventBuffer buf;
        buf.reserve (256);
        auto* melody = dynamic_cast<m2m::MelodyEngine*> (&engine);
        auto* beatbox = dynamic_cast<m2m::BeatboxEngine*> (&engine);
        m2m::HitInfo hits[64];

        const auto hashEvents = [&] (std::int64_t blockStart)
        {
            for (const auto& e : buf)
            {
                fnv (run.hash, blockStart + e.sampleOffset);
                fnv (run.hash, static_cast<int> (e.type));
                fnv (run.hash, e.channel);
                fnv (run.hash, e.note);
                fnv (run.hash, e.velocity);
                fnv (run.hash, e.bend);
            }
            buf.clear();
        };

        const auto block = static_cast<std::size_t> (blockSize);
        for (std::size_t start = 0; start < audio.size(); start += block)
        {
            const auto n = static_cast<int> (std::min (block, audio.size() - start));
            const auto t0 = Clock::now();
            engine.process (audio.data() + start, n, buf);
            const double dt = std::chrono::duration<double> (Clock::now() - t0).count();
            run.processSec += dt;
            run.blockMicros.push_back (1e6 * dt);
            ++run.blocks;
            hashEvents (static_cast<std::int64_t> (start));
            if (melody != nullptr)
            {
                fnv (run.hash, melody->currentFrequencyHz());
                fnv (run.hash, melody->currentPitchMidi());
                fnv (run.hash, melody->currentConfidence());
                fnv (run.hash, melody->inputLevelDb());
                fnv (run.hash, melody->lastPitchBend());
            }
            if (beatbox != nullptr)
            {
                fnv (run.hash, beatbox->inputLevelDb());
                int k = 0;
                while ((k = beatbox->getRecentHits (hits, 64)) > 0)
                    for (int i = 0; i < k; ++i)
                    {
                        fnv (run.hash, hits[i].onsetSample);
                        fnv (run.hash, hits[i].emitSample);
                        fnv (run.hash, static_cast<int> (hits[i].cls));
                        fnv (run.hash, hits[i].score);
                        fnv (run.hash, hits[i].velocity);
                        fnv (run.hash, hits[i].accepted);
                        for (const float f : hits[i].features.v)
                            fnv (run.hash, f);
                    }
            }
        }
        engine.flush (buf, 0);
        hashEvents (static_cast<std::int64_t> (audio.size()));
        run.audioSec += static_cast<double> (audio.size()) / sampleRate;
    }

    int cmdBench (const Args& args)
    {
        Common c;
        if (! parseCommon (args, c, false))
            return kUsage;
        if (! args.positional.empty())
        {
            std::fprintf (stderr, "error: bench takes no positional arguments\n");
            return kUsage;
        }

        std::vector<int> blocks;
        for (const auto& b : split (args.get ("--blocks", "64,128,512"), ','))
        {
            int v = 0;
            if (! parseInt (b, v))
            {
                std::fprintf (stderr, "error: --blocks needs positive integers, got '%s'\n", b.c_str());
                return kUsage;
            }
            blocks.push_back (v);
        }
        int repeat = 3;
        if (args.has ("--repeat") && ! parseInt (args.get ("--repeat"), repeat))
        {
            std::fprintf (stderr, "error: --repeat needs a positive integer\n");
            return kUsage;
        }
        std::vector<std::string> wanted;
        if (args.has ("--configs"))
            wanted = split (args.get ("--configs"), ',');

        // Signals: every scenario of the mode, rendered once per mode.
        std::map<std::string, std::vector<std::vector<float>>> signals;
        const auto signalsFor = [&] (const std::string& mode) -> const std::vector<std::vector<float>>&
        {
            auto& s = signals[mode];
            if (s.empty())
            {
                std::vector<std::string> names;
                const std::string spec = args.get ("--scenarios", "all-" + mode);
                if (resolveScenarios (spec, names))
                    for (const auto& info : scenarioCatalogue())
                        if (categoryName (info.category) == mode
                            && std::find (names.begin(), names.end(), info.name) != names.end())
                            if (const auto sc = makeScenario (info.name, c.sampleRate))
                                s.push_back (sc->audio);
            }
            return s;
        };

        std::printf ("%-18s %6s %8s %9s %10s %10s %10s  %s\n", "config", "block", "audio s", "cpu %",
                     "mean us", "p99 us", "worst us", "output hash");
        Json report = reportHeader ("bench", c);
        Json rows = Json::array();
        int ran = 0;
        for (const auto& cfg : benchConfigs())
        {
            if (! wanted.empty() && std::find (wanted.begin(), wanted.end(), cfg.name) == wanted.end())
                continue;
            Common cc = c;
            cc.mode = cfg.mode;
            cc.settings.values = cfg.sets;
            cc.settings.values.insert (cc.settings.values.end(), c.settings.values.begin(), c.settings.values.end());
            int rc = kOk;
            if (engineOrComplain (cc, rc) == nullptr)
                return rc;
            const auto& sigs = signalsFor (cfg.mode);
            if (sigs.empty())
                continue;
            ++ran;

            for (const int bs : blocks)
            {
                // Best of `repeat` for each statistic (least disturbed by the OS);
                // the hash must agree across repeats.
                double bestCpu = 1e30, bestMean = 1e30, bestP99 = 1e30, bestWorst = 1e30, audioSec = 0.0;
                std::uint64_t hash = 0;
                for (int r = 0; r < repeat; ++r)
                {
                    BenchRun run;
                    run.blockMicros.reserve (1 << 16);
                    for (const auto& sig : sigs)
                    {
                        auto engine = engineOrComplain (cc, rc);
                        benchOne (*engine, sig, c.sampleRate, bs, run);
                    }
                    if (r > 0 && run.hash != hash)
                    {
                        std::fprintf (stderr, "error: %s output differs between repeats\n", cfg.name);
                        return kMismatch;
                    }
                    hash = run.hash;
                    audioSec = run.audioSec;
                    auto sorted = run.blockMicros;
                    std::sort (sorted.begin(), sorted.end());
                    const double p99 = sorted[std::min (sorted.size() - 1, sorted.size() * 99 / 100)];
                    bestCpu = std::min (bestCpu, 100.0 * run.processSec / run.audioSec);
                    bestMean = std::min (bestMean, 1e6 * run.processSec / static_cast<double> (run.blocks));
                    bestP99 = std::min (bestP99, p99);
                    bestWorst = std::min (bestWorst, sorted.back());
                }
                char hashText[17];
                std::snprintf (hashText, sizeof (hashText), "%016llx", static_cast<unsigned long long> (hash));
                std::printf ("%-18s %6d %8.1f %9.3f %10.2f %10.2f %10.2f  %s\n", cfg.name, bs, audioSec, bestCpu,
                             bestMean, bestP99, bestWorst, hashText);
                Json row = Json::object();
                row["config"] = std::string (cfg.name);
                row["blockSize"] = bs;
                row["audioSec"] = audioSec;
                row["cpuPercent"] = bestCpu;
                row["meanBlockMicros"] = bestMean;
                row["p99BlockMicros"] = bestP99;
                row["worstBlockMicros"] = bestWorst;
                row["outputHash"] = std::string (hashText);
                rows.push (std::move (row));
            }
        }
        if (ran == 0)
        {
            std::fprintf (stderr, "error: no configuration selected (melody-free, melody-lock, melody-lock-bend, beatbox)\n");
            return kUsage;
        }
        std::printf ("cpu %% = process time / audio time (one core, best of %d); worst = slowest block\n", repeat);
        if (args.has ("--report"))
        {
            report["rows"] = std::move (rows);
            std::string err;
            if (! writeJsonFile (args.get ("--report"), report, err))
            {
                std::fprintf (stderr, "error: %s\n", err.c_str());
                return kIoError;
            }
            std::printf ("  wrote %s\n", args.get ("--report").c_str());
        }
        return kOk;
    }

    int cmdKey (const Args& args)
    {
        Common c;
        if (! parseCommon (args, c, false))
            return kUsage;
        c.mode = "melody";
        if (args.positional.size() != 1)
        {
            std::fprintf (stderr, "error: key needs one input WAV file or scenario name\n");
            return kUsage;
        }
        std::optional<m2m::Key> expected;
        if (args.has ("--expect-key"))
        {
            m2m::Key k;
            if (! parseKey (args.get ("--expect-key"), k))
            {
                std::fprintf (stderr, "error: --expect-key needs a key like \"A minor\" or \"F# major\"\n");
                return kUsage;
            }
            expected = k;
        }

        int erc = kOk;
        auto engine = engineOrComplain (c, erc);
        if (engine == nullptr)
            return erc;
        auto* melody = dynamic_cast<m2m::MelodyEngine*> (engine.get());
        if (melody == nullptr)
            return kNoEngine;

        // Input: a WAV file, else a scenario name.
        const std::string input = args.positional[0];
        std::vector<float> mono;
        double sampleRate = c.sampleRate;
        std::string err;
        if (fs::exists (input))
        {
            WavData wav;
            if (! readWav (input, wav, err))
            {
                std::fprintf (stderr, "error: %s\n", err.c_str());
                return kIoError;
            }
            mono = mixToMono (wav);
            sampleRate = wav.sampleRate;
        }
        else if (hasScenario (input))
        {
            auto sc = makeScenario (input, c.sampleRate);
            mono = std::move (sc->audio);
        }
        else
        {
            std::fprintf (stderr, "error: '%s' is neither a file nor a scenario (see 'm2m-cli scenarios')\n", input.c_str());
            return kIoError;
        }

        // Fed exactly like the plugin: after every engine block, the
        // engine's (unsnapped) pitch while a note sounds, for the block's length.
        m2m::KeyDetector fromPitch;
        std::int64_t lastEnd = 0;
        RunOptions ro;
        ro.blockSize = c.blockSize;
        ro.flushAtEnd = false;
        ro.afterBlock = [&] (std::int64_t end)
        {
            const double secs = static_cast<double> (end - lastEnd) / sampleRate;
            lastEnd = end;
            fromPitch.addMelodyFrame (melody->currentPitchMidi(), melody->activeNote() >= 0, secs);
        };
        const auto result = runEngine (*engine, mono, sampleRate, ro);

        // For comparison: the emitted notes (before transpose), by duration.
        m2m::KeyDetector fromNotes;
        const int transpose = melody->getParams().transpose;
        for (const auto& n : result.notes)
            fromNotes.addNote (n.midiNote - transpose, n.offsetSec - n.onsetSec);

        const auto e = fromPitch.estimate();
        const auto en = fromNotes.estimate();
        const auto learned = fromPitch.learnedPitchClasses();
        const auto fit = m2m::KeyDetector::fitScale (learned, fromPitch.histogram());

        std::printf ("m2m-cli key: '%s' (%.2f s, %zu notes)\n", input.c_str(), result.durationSec(), result.notes.size());
        if (! c.settings.empty())
            std::printf ("  engine: %s\n", m2m::cli::describeEngine (c.mode, *engine).c_str());
        std::printf ("  key:        %-10s r %.3f  confidence %3.0f %%%s\n", keyName (e.key).c_str(),
                     static_cast<double> (e.correlation), 100.0 * static_cast<double> (e.confidence),
                     e.valid ? "" : "  (not enough material)");
        std::printf ("  runner-up:  %-10s r %.3f\n", keyName (e.runnerUp).c_str(), static_cast<double> (e.runnerUpCorrelation));
        std::printf ("  from notes: %-10s r %.3f  confidence %3.0f %%\n", keyName (en.key).c_str(),
                     static_cast<double> (en.correlation), 100.0 * static_cast<double> (en.confidence));
        std::printf ("  sung: %.2f s; notes held: %s -> fits %s\n", e.seconds, pitchClassList (learned).c_str(),
                     fit.scale == m2m::Scale::Off ? "chromatic only" : keyName (fit).c_str());
        std::printf ("  histogram (s):");
        for (int pc = 0; pc < 12; ++pc)
            std::printf (" %s %.2f", m2m::KeyDetector::rootName (pc), fromPitch.histogram()[static_cast<std::size_t> (pc)]);
        std::printf ("\n");

        int rc = kOk;
        if (expected)
        {
            const bool ok = e.valid && e.key == *expected;
            std::printf ("  expected %s: %s\n", keyName (*expected).c_str(), ok ? "ok" : "MISMATCH");
            if (! ok)
                rc = kKeyMismatch;
        }

        if (args.has ("--report"))
        {
            Json report = reportHeader ("key", c);
            report["input"] = input;
            report["engine"] = m2m::cli::describeEngine (c.mode, *engine);
            report["estimate"] = keyEstimateJson (e);
            report["fromNotes"] = keyEstimateJson (en);
            report["learnedPitchClasses"] = pitchClassList (learned);
            report["fitScale"] = fit.scale == m2m::Scale::Off ? std::string ("chromatic") : keyName (fit);
            Json hist = Json::array();
            for (double v : fromPitch.histogram())
                hist.push (v);
            report["histogram"] = std::move (hist);
            if (expected)
                report["expected"] = keyName (*expected);
            if (writeJsonFile (args.get ("--report"), report, err))
                std::printf ("  wrote %s\n", args.get ("--report").c_str());
            else
            {
                std::fprintf (stderr, "error: %s\n", err.c_str());
                return kIoError;
            }
        }
        return rc;
    }
}

int main (int argc, char** argv)
{
    if (argc < 2)
    {
        printUsage();
        return kUsage;
    }

    const std::string cmd = argv[1];
    if (cmd == "--help" || cmd == "-h" || cmd == "help")
    {
        printUsage();
        return kOk;
    }
    if (cmd == "--version")
    {
        std::printf ("m2m-cli %s\n", kVersion);
        return kOk;
    }

    Args args;
    std::string err;
    if (! parseArgs (argc, argv, 2, args, err))
    {
        std::fprintf (stderr, "error: %s\n", err.c_str());
        return kUsage;
    }
    if (args.flags.count ("--help") > 0 || args.flags.count ("-h") > 0)
    {
        printUsage();
        return kOk;
    }

    if (cmd == "run")       return cmdRun (args);
    if (cmd == "gen")       return cmdGen (args);
    if (cmd == "scenarios") return cmdScenarios();
    if (cmd == "settings")  return cmdSettings (args);
    if (cmd == "eval")      return cmdEval (args);
    if (cmd == "take")      return cmdTake (args);
    if (cmd == "corpus")    return cmdCorpus (args);
    if (cmd == "key")       return cmdKey (args);
    if (cmd == "bench")     return cmdBench (args);

    std::fprintf (stderr, "error: unknown command '%s'\n", cmd.c_str());
    printUsage();
    return kUsage;
}
