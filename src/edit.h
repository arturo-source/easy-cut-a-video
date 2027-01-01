// The result as a list of pieces of the source, and what removing or moving a part of it gives.
// Nothing here touches files. Times are seconds of the result.
#pragma once

#include "source.h"

// A place in the result where an edge can go.
struct Bound {
    double time;
    int piece;
    int mark;
    bool start; // the picture can begin here
};

class Edit
{
public:
    Edit() = default;
    // `source` has to outlive this.
    Edit(const Source &source, Pieces pieces);

    const Pieces &pieces() const { return m_pieces; }
    const std::vector<Bound> &bounds() const { return m_bounds; }
    double total() const { return m_total; }
    // Where each piece after the first begins.
    std::vector<double> joins() const;

    // Positions in bounds().
    int nearest(double time) const;
    int nearestStart(double time) const;
    // The bound `steps` further on, counting only starts if asked, without leaving the video.
    int step(int bound, int steps, bool onlyStarts) const;

    // The pieces without what lies between two bounds, or with it put at a third one. The bounds
    // where the picture has to begin again must be starts.
    Pieces removed(int from, int to) const;
    Pieces moved(int from, int to, int target) const;

    // The moment of the frame on screen at `time`, and of the ones around it.
    double frameAt(double time) const { return frame(time, 0); }
    double frameBefore(double time) const { return frame(time, -1); }
    double frameAfter(double time) const { return frame(time, 1); }

    // Loudest moment of the sound between two times, from 0 to 1.
    double loudness(double from, double to) const;

private:
    struct Placed {
        Piece piece;
        double time;
    };
    std::vector<Placed> splitAt(std::vector<int> bounds) const;
    double frame(double time, int step) const;
    int pieceAt(double time) const;

    const Source *m_source = nullptr;
    Pieces m_pieces;
    std::vector<double> m_starts; // where each piece begins
    std::vector<Bound> m_bounds;
    std::vector<int> m_startBounds;
    double m_total = 0;
};
