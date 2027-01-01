#ifndef ZONES_RECORD_H
#define ZONES_RECORD_H

#include <cstdint>
#include <vector>

/**
 * The rider's FTP, max / threshold heart rate and zone limits as a head unit
 * writes them into a FIT file: global message 7 (zones_target) and message 216
 * (time_in_zone, the one that references the session first). Every value has
 * a has-flag (FIT invalid value = absent). The boundary lists are the
 * `*_zone_high_boundary` arrays as written, verbatim, in file order: bpm for
 * heart rate, watts for power. Empty when the file has none (or when any entry
 * of the array is invalid, so a hole never shifts the zones).
 */
struct ZonesRecord {
    bool hasFtpW = false;
    uint16_t ftpW = 0;
    bool hasMaxHr = false;
    uint8_t maxHr = 0;
    bool hasThresholdHr = false;
    uint8_t thresholdHr = 0;
    // The rider profile of the head unit (user_profile, 3).
    bool hasWeightKg = false;
    double weightKg = 0;
    bool hasHeightCm = false;
    uint16_t heightCm = 0;
    bool hasRestingHr = false;
    uint8_t restingHr = 0;
    std::vector<uint8_t> hrHighBoundaries;
    std::vector<uint16_t> powerHighBoundaries;

    bool empty() const {
        return !hasFtpW && !hasMaxHr && !hasThresholdHr && !hasWeightKg && !hasHeightCm && !hasRestingHr && hrHighBoundaries.empty() && powerHighBoundaries.empty();
    }

    /** Fill every part that is still missing from `other` (this one wins). */
    void fillFrom(const ZonesRecord& other) {
        if (!hasFtpW && other.hasFtpW) { hasFtpW = true; ftpW = other.ftpW; }
        if (!hasMaxHr && other.hasMaxHr) { hasMaxHr = true; maxHr = other.maxHr; }
        if (!hasThresholdHr && other.hasThresholdHr) { hasThresholdHr = true; thresholdHr = other.thresholdHr; }
        if (!hasWeightKg && other.hasWeightKg) { hasWeightKg = true; weightKg = other.weightKg; }
        if (!hasHeightCm && other.hasHeightCm) { hasHeightCm = true; heightCm = other.heightCm; }
        if (!hasRestingHr && other.hasRestingHr) { hasRestingHr = true; restingHr = other.restingHr; }
        if (hrHighBoundaries.empty()) hrHighBoundaries = other.hrHighBoundaries;
        if (powerHighBoundaries.empty()) powerHighBoundaries = other.powerHighBoundaries;
    }
};

#endif // ZONES_RECORD_H
