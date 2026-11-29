#pragma once
#include <vector>
namespace jcut::alignment {
struct Anchor { double reference = 0, candidate = 0, correlation = 0; bool accepted = false; };
struct Knot { double reference = 0, candidate = 0; };
struct Segment {
    double slope = 1, offset = 0, rmsError = 0;
    double referenceStart = 0, referenceEnd = 0;
    std::vector<Knot> knots;
};
struct Model {
    double slope = 1, offset = 0, rmsError = 0;
    std::vector<Segment> segments;
    std::vector<Anchor> anchors;
    std::vector<Knot> knots;
};
struct Options {
    double featureRate = 16000.0 / 533.0;
    double windowSeconds = 60, stepSeconds = 120, searchSeconds = 120;
    double minimumCorrelation = 0.35, maximumResidualSeconds = 0.3;
};
std::vector<double> normalizedOnsets(const std::vector<double>& rms);
Model fitModel(std::vector<Anchor> anchors, const Options& options = {});
Model align(const std::vector<double>& reference, const std::vector<double>& candidate,
            const Options& options = {});
}
