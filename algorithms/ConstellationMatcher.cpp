/*
 * BLastro - Astronomical Image Processing Software
 * Copyright (C) 2026 Benjamin Land
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "ConstellationMatcher.h"
#include <cmath>
#include <algorithm>
#include <map>
#include <set>
#include <QDebug>

namespace blastro {

std::vector<Triangle> ConstellationMatcher::buildTriangles(const std::vector<Star>& stars, int kNearest) {
    std::vector<Triangle> triangles;
    int numStars = stars.size();
    if (numStars < 3) return triangles;

    // For each star, find its k-nearest neighbors
    for (int i = 0; i < numStars; ++i) {
        const Star& p = stars[i];

        // Compute distances to all other stars
        std::vector<std::pair<double, int>> neighbors;
        neighbors.reserve(numStars - 1);
        for (int j = 0; j < numStars; ++j) {
            if (i == j) continue;
            const Star& other = stars[j];
            double dx = p.x - other.x;
            double dy = p.y - other.y;
            double distSq = dx * dx + dy * dy;
            neighbors.push_back({distSq, j});
        }

        // Sort neighbors by distance
        std::sort(neighbors.begin(), neighbors.end());

        // Select up to kNearest neighbors
        int limit = std::min(kNearest, static_cast<int>(neighbors.size()));
        std::vector<Star> localStars;
        localStars.reserve(limit);
        for (int k = 0; k < limit; ++k) {
            localStars.push_back(stars[neighbors[k].second]);
        }

        // Form triangles among neighbors (combinations of 2)
        int numLocal = localStars.size();
        for (int aIdx = 0; aIdx < numLocal; ++aIdx) {
            for (int bIdx = aIdx + 1; bIdx < numLocal; ++bIdx) {
                const Star& a = localStars[aIdx];
                const Star& b = localStars[bIdx];

                // Side lengths
                double d_ab = std::sqrt((a.x - b.x)*(a.x - b.x) + (a.y - b.y)*(a.y - b.y));
                double d_bp = std::sqrt((b.x - p.x)*(b.x - p.x) + (b.y - p.y)*(b.y - p.y));
                double d_pa = std::sqrt((p.x - a.x)*(p.x - a.x) + (p.y - a.y)*(p.y - a.y));

                // Canonically associate opposite vertices
                // Side L0 is d_ab, opposite is p
                // Side L1 is d_bp, opposite is a
                // Side L2 is d_pa, opposite is b
                std::vector<std::pair<double, Star>> sides = {
                    {d_ab, p},
                    {d_bp, a},
                    {d_pa, b}
                };

                // Sort sides by distance descending
                std::sort(sides.begin(), sides.end(), [](const auto& lhs, const auto& rhs) {
                    return lhs.first > rhs.first;
                });

                // Skip degenerate triangles or extremely small ones
                if (sides[0].first < 5.0) continue;

                Triangle tri;
                double maxSide = sides[0].first;
                tri.dists[0] = 1.0;                          // longest side normalised to 1
                tri.dists[1] = sides[1].first / maxSide;     // ratio ∈ (0,1]
                tri.dists[2] = sides[2].first / maxSide;     // ratio ∈ (0,1], ≤ dists[1]
                tri.abc[0] = sides[0].second;
                tri.abc[1] = sides[1].second;
                tri.abc[2] = sides[2].second;
                triangles.push_back(tri);
            }
        }
    }

    return triangles;
}

AlignmentResult ConstellationMatcher::match(const std::vector<Star>& refStars,
                                             const std::vector<Star>& targetStars,
                                             int kNearest,
                                             double matchTolerance,
                                             bool useAffine,
                                             int maxStars,
                                             bool allowScaleChange) {
    AlignmentResult result;
    if (refStars.size() < 3 || targetStars.size() < 3) {
        return result;
    }

    std::vector<Star> refSorted = refStars;
    if (maxStars > 0 && refSorted.size() > static_cast<size_t>(maxStars)) {
        std::sort(refSorted.begin(), refSorted.end(), [](const Star& a, const Star& b) {
            return a.snr > b.snr;
        });
        refSorted.resize(maxStars);
    }

    std::vector<Star> targetSorted = targetStars;
    if (maxStars > 0 && targetSorted.size() > static_cast<size_t>(maxStars)) {
        std::sort(targetSorted.begin(), targetSorted.end(), [](const Star& a, const Star& b) {
            return a.snr > b.snr;
        });
        targetSorted.resize(maxStars);
    }


    // -----------------------------------------------------------------------
    // Helper: run iterative Procrustes + RANSAC on a set of (ref, target)
    // star pairs and populate result if at least 3 inliers are found.
    // -----------------------------------------------------------------------
    struct StarPair { Star ref; Star target; };

    auto ransac = [&](std::vector<StarPair>& pairs) -> AlignmentResult {
        AlignmentResult r;
        if (pairs.size() < 3) return r;

        double dx = 0.0, dy = 0.0, theta = 0.0;
        std::array<double, 6> trans = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0};
        std::vector<bool> inliers(pairs.size(), true);
        int numInliers = pairs.size();
        bool localUseAffine = useAffine;

        for (int iter = 0; iter < 15; ++iter) {
            if (numInliers < 3) break;

            if (localUseAffine) {
                double mrx = 0.0, mry = 0.0, mtx = 0.0, mty = 0.0;
                for (size_t i = 0; i < pairs.size(); ++i) {
                    if (!inliers[i]) continue;
                    mrx += pairs[i].ref.x;    mry += pairs[i].ref.y;
                    mtx += pairs[i].target.x; mty += pairs[i].target.y;
                }
                mrx /= numInliers; mry /= numInliers;
                mtx /= numInliers; mty /= numInliers;

                // Solve the centered 2x2 normal system for linear part (a, b; c, d)
                // to avoid ill-conditioning on large sensor coordinates.
                double Suu = 0.0, Suv = 0.0, Svv = 0.0;
                double Sup = 0.0, Svp = 0.0, Suq = 0.0, Svq = 0.0;
                for (size_t i = 0; i < pairs.size(); ++i) {
                    if (!inliers[i]) continue;
                    double u = pairs[i].target.x - mtx;
                    double v = pairs[i].target.y - mty;
                    double p = pairs[i].ref.x    - mrx;
                    double q = pairs[i].ref.y    - mry;

                    Suu += u * u;
                    Suv += u * v;
                    Svv += v * v;
                    Sup += u * p;
                    Svp += v * p;
                    Suq += u * q;
                    Svq += v * q;
                }

                double det = Suu * Svv - Suv * Suv;
                if (std::abs(det) < 1e-9) {
                    localUseAffine = false;
                } else {
                    double invDet = 1.0 / det;
                    double a = ( Svv * Sup - Suv * Svp) * invDet;
                    double b = (-Suv * Sup + Suu * Svp) * invDet;
                    double c = ( Svv * Suq - Suv * Svq) * invDet;
                    double d = (-Suv * Suq + Suu * Svq) * invDet;

                    double tx = mrx - (a * mtx + b * mty);
                    double ty = mry - (c * mtx + d * mty);

                    trans = {a, b, tx, c, d, ty};
                    dx = tx;
                    dy = ty;
                    theta = std::atan2(c - b, a + d);
                }
            }

            if (!localUseAffine) {
                double mrx = 0, mry = 0, mtx = 0, mty = 0;
                for (size_t i = 0; i < pairs.size(); ++i) {
                    if (!inliers[i]) continue;
                    mrx += pairs[i].ref.x;   mry += pairs[i].ref.y;
                    mtx += pairs[i].target.x; mty += pairs[i].target.y;
                }
                mrx /= numInliers; mry /= numInliers;
                mtx /= numInliers; mty /= numInliers;

                double Sxx=0, Sxy=0, Syx=0, Syy=0;
                for (size_t i = 0; i < pairs.size(); ++i) {
                    if (!inliers[i]) continue;
                    double rx = pairs[i].ref.x    - mrx, ry = pairs[i].ref.y    - mry;
                    double tx = pairs[i].target.x - mtx, ty = pairs[i].target.y - mty;
                    Sxx += tx*rx; Sxy += tx*ry; Syx += ty*rx; Syy += ty*ry;
                }
                theta = std::atan2(Sxy - Syx, Sxx + Syy);
                double cosT = std::cos(theta), sinT = std::sin(theta);
                dx = mrx - (mtx*cosT - mty*sinT);
                dy = mry - (mty*cosT + mtx*sinT);
                trans = {cosT, -sinT, dx, sinT, cosT, dy};
            }

            double iterThresh = matchTolerance;
            if (iter >= 3) iterThresh = std::min(iterThresh, 1.5);
            if (iter >= 6) iterThresh = std::min(iterThresh, 0.8);
            
            int nextN = 0;
            std::vector<bool> next(pairs.size(), false);
            for (size_t i = 0; i < pairs.size(); ++i) {
                double tx = pairs[i].target.x, ty = pairs[i].target.y;
                double px = trans[0]*tx + trans[1]*ty + trans[2];
                double py = trans[3]*tx + trans[4]*ty + trans[5];
                double res = std::hypot(pairs[i].ref.x - px,
                                       pairs[i].ref.y - py);
                if (res < iterThresh) { next[i] = true; nextN++; }
            }
            if (next == inliers && iter >= 6) break;
            inliers = next; numInliers = nextN;
        }

        if (numInliers < 3) return r;

        double sse = 0;
        for (size_t i = 0; i < pairs.size(); ++i) {
            if (!inliers[i]) continue;
            double tx = pairs[i].target.x, ty = pairs[i].target.y;
            double px = trans[0]*tx + trans[1]*ty + trans[2];
            double py = trans[3]*tx + trans[4]*ty + trans[5];
            double ex = pairs[i].ref.x - px;
            double ey = pairs[i].ref.y - py;
            sse += ex*ex + ey*ey;
        }
        r.success = true; r.dx = dx; r.dy = dy; r.theta = theta; r.transform = trans;
        r.rmsError = std::sqrt(sse / numInliers); r.matchedStars = numInliers;
        return r;
    };

    // -----------------------------------------------------------------------
    // Helper: given an initial affine transform (target -> ref), collect all
    // mutually-closest (ref, target) star pairs within searchRadius across
    // the FULL refSorted/targetSorted lists and refine with ransac().
    // -----------------------------------------------------------------------
    auto refineGlobally = [&](const std::array<double, 6>& initTrans, double searchRadius) -> AlignmentResult {
        std::array<double, 6> curTrans = initTrans;
        AlignmentResult best;
        double radii[2] = { std::max(searchRadius, matchTolerance * 3.0), std::max(matchTolerance * 1.5, 4.0) };
        for (int pass = 0; pass < 2; ++pass) {
            const double radSq = radii[pass] * radii[pass];
            std::vector<StarPair> globalPairs;
            globalPairs.reserve(std::min(refSorted.size(), targetSorted.size()));

            for (size_t j = 0; j < targetSorted.size(); ++j) {
                const Star& t = targetSorted[j];
                double px = curTrans[0] * t.x + curTrans[1] * t.y + curTrans[2];
                double py = curTrans[3] * t.x + curTrans[4] * t.y + curTrans[5];

                int bestRef = -1;
                double bestDistSq = radSq;
                for (size_t i = 0; i < refSorted.size(); ++i) {
                    double ex = refSorted[i].x - px;
                    double ey = refSorted[i].y - py;
                    double d2 = ex * ex + ey * ey;
                    if (d2 < bestDistSq) {
                        bestDistSq = d2;
                        bestRef = static_cast<int>(i);
                    }
                }
                if (bestRef >= 0) {
                    globalPairs.push_back({refSorted[bestRef], t});
                }
            }

            AlignmentResult refined = ransac(globalPairs);
            if (!refined.success) break;
            best = refined;
            curTrans = refined.transform;
        }
        return best;
    };

    // -----------------------------------------------------------------------
    // PASS 1: Vote-based Hough transform for translation (and 180° flip).
    //   Tries fine binning first, then a coarser bin to tolerate ~1-2°
    //   rotation (e.g. meridian flip cone error on large sensors).
    //   Any seed fit is immediately expanded globally across all stars.
    // -----------------------------------------------------------------------
    double maxX = 0, maxY = 0;
    for (const auto& s : refSorted)    { maxX = std::max(maxX, s.x); maxY = std::max(maxY, s.y); }
    for (const auto& s : targetSorted) { maxX = std::max(maxX, s.x); maxY = std::max(maxY, s.y); }
    double estW = maxX + 50.0;
    double estH = maxY + 50.0;

    const double fineBinW = (matchTolerance > 0.5) ? matchTolerance : 3.0;
    const double coarseBinW = std::max(15.0, std::hypot(estW, estH) * 0.005);
    const double binWidths[2] = { fineBinW, coarseBinW };

    struct VoteKey {
        int bx, by, flipped;
        bool operator<(const VoteKey& o) const {
            if (bx != o.bx) return bx < o.bx;
            if (by != o.by) return by < o.by;
            return flipped < o.flipped;
        }
    };

    for (int passIdx = 0; passIdx < 2; ++passIdx) {
        const double binW = binWidths[passIdx];
        std::map<VoteKey, std::vector<std::pair<int,int>>> votes;

        for (int i = 0; i < (int)refSorted.size(); ++i) {
            const Star& r = refSorted[i];
            for (int j = 0; j < (int)targetSorted.size(); ++j) {
                const Star& t = targetSorted[j];
                votes[{(int)std::floor((r.x - t.x)/binW),
                       (int)std::floor((r.y - t.y)/binW), 0}].emplace_back(i, j);
                votes[{(int)std::floor((r.x - (estW - t.x))/binW),
                       (int)std::floor((r.y - (estH - t.y))/binW), 1}].emplace_back(i, j);
            }
        }

        int bestCount = 0; VoteKey bestKey{0,0,0};
        for (const auto& [key, pairs] : votes) {
            if ((int)pairs.size() > bestCount) { bestCount = pairs.size(); bestKey = key; }
        }

        if (bestCount >= 3) {
            std::vector<StarPair> cands;
            std::set<std::pair<int,int>> used;
            for (int dbx = -1; dbx <= 1; ++dbx) {
                for (int dby = -1; dby <= 1; ++dby) {
                    VoteKey k{bestKey.bx+dbx, bestKey.by+dby, bestKey.flipped};
                    auto it = votes.find(k);
                    if (it == votes.end()) continue;
                    for (auto [i, j] : it->second) {
                        if (used.count({i,j})) continue;
                        used.insert({i,j});
                        Star ts = targetSorted[j];
                        if (bestKey.flipped) {
                            ts.x = estW - ts.x;
                            ts.y = estH - ts.y;
                        }
                        cands.push_back({refSorted[i], ts});
                    }
                }
            }
            auto r = ransac(cands);
            if (r.success) {
                if (bestKey.flipped) {
                    double new_tx = r.transform[0] * estW + r.transform[1] * estH + r.transform[2];
                    double new_ty = r.transform[3] * estW + r.transform[4] * estH + r.transform[5];
                    r.transform[0] = -r.transform[0];
                    r.transform[1] = -r.transform[1];
                    r.transform[2] = new_tx;
                    r.transform[3] = -r.transform[3];
                    r.transform[4] = -r.transform[4];
                    r.transform[5] = new_ty;
                    r.dx = new_tx;
                    r.dy = new_ty;
                    r.theta = std::atan2(r.transform[3] - r.transform[1], r.transform[0] + r.transform[4]);
                }

                // Expand the seed transform globally across ALL stars in refSorted/targetSorted
                auto globalRes = refineGlobally(r.transform, std::max(binW * 2.0, 15.0));
                if (globalRes.success && globalRes.matchedStars >= r.matchedStars) {
                    r = globalRes;
                }
                // Accept if we have a solid full-frame match (or on the second pass)
                if (r.matchedStars >= 8 || passIdx == 1) {
                    return r;
                }
            }
        }
    }

    // -----------------------------------------------------------------------
    // PASS 2: Triangle-ratio RANSAC for arbitrary rotations (0..360°).
    //   Uses top brightest stars to build triangles, binary-searches on
    //   normalised side ratio dists[1], and evaluates each candidate rigid
    //   hypothesis directly against the full star field.
    // -----------------------------------------------------------------------
    const size_t triStarLimit = 60;
    std::vector<Star> refTriStars(refSorted.begin(), refSorted.begin() + std::min(refSorted.size(), triStarLimit));
    std::vector<Star> tgtTriStars(targetSorted.begin(), targetSorted.begin() + std::min(targetSorted.size(), triStarLimit));

    std::vector<Triangle> refTris    = buildTriangles(refTriStars,    kNearest);
    std::vector<Triangle> targetTris = buildTriangles(tgtTriStars, kNearest);

    if (refTris.empty() || targetTris.empty()) return result;

    std::sort(targetTris.begin(), targetTris.end(), [](const Triangle& a, const Triangle& b) {
        return a.dists[1] < b.dists[1];
    });

    const double ratioTol = 0.006;
    const double ratioTolSq = ratioTol * ratioTol;
    const double verifyRadSq = std::pow(std::max(matchTolerance * 2.0, 6.0), 2);
    const int targetGoodMatches = std::max(12, static_cast<int>(std::min(refSorted.size(), targetSorted.size()) * 0.25));

    int bestHypInliers = 2;
    std::array<double, 6> bestHypTrans = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0};
    int evaluatedHyps = 0;
    const int maxEvaluatedHyps = 6000;

    for (size_t i = 0; i < refTris.size() && evaluatedHyps < maxEvaluatedHyps; ++i) {
        const Triangle& rt = refTris[i];
        double lowVal = rt.dists[1] - ratioTol;
        double highVal = rt.dists[1] + ratioTol;

        auto it = std::lower_bound(targetTris.begin(), targetTris.end(), lowVal,
                                   [](const Triangle& t, double val) { return t.dists[1] < val; });

        for (; it != targetTris.end() && it->dists[1] <= highVal && evaluatedHyps < maxEvaluatedHyps; ++it) {
            const Triangle& tt = *it;
            double d1 = rt.dists[1] - tt.dists[1];
            double d2 = rt.dists[2] - tt.dists[2];
            if (d1 * d1 + d2 * d2 >= ratioTolSq) continue;

            // Check scale consistency using longest side (vertices 1 and 2)
            double rSide = std::hypot(rt.abc[1].x - rt.abc[2].x, rt.abc[1].y - rt.abc[2].y);
            double tSide = std::hypot(tt.abc[1].x - tt.abc[2].x, tt.abc[1].y - tt.abc[2].y);
            if (tSide < 1e-6) continue;
            double scale = rSide / tSide;
            const double minScale = allowScaleChange ? 0.15 : 0.95;
            const double maxScale = allowScaleChange ? 6.50 : 1.05;
            if (scale < minScale || scale > maxScale) continue;

            std::array<double, 6> hypTrans = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0};

            if (allowScaleChange && useAffine) {
                // Solve exact 2D affine transform mapping the 3 triangle vertices tt.abc -> rt.abc
                // (handles arbitrary rotation, scale change, and mirror flips).
                const double x0 = tt.abc[0].x, y0 = tt.abc[0].y;
                const double x1 = tt.abc[1].x - x0, y1 = tt.abc[1].y - y0;
                const double x2 = tt.abc[2].x - x0, y2 = tt.abc[2].y - y0;
                const double detT = x1 * y2 - x2 * y1;
                if (std::abs(detT) < 1e-3) continue;

                const double u0 = rt.abc[0].x, v0 = rt.abc[0].y;
                const double u1 = rt.abc[1].x - u0, v1 = rt.abc[1].y - v0;
                const double u2 = rt.abc[2].x - u0, v2 = rt.abc[2].y - v0;

                const double invDetT = 1.0 / detT;
                const double a = ( u1 * y2 - u2 * y1) * invDetT;
                const double b = (-u1 * x2 + u2 * x1) * invDetT;
                const double c = ( v1 * y2 - v2 * y1) * invDetT;
                const double d = (-v1 * x2 + v2 * x1) * invDetT;

                // Reject excessively sheared / anisotropic transforms (astronomical frames have nearly square pixels)
                const double col1 = std::hypot(a, c);
                const double col2 = std::hypot(b, d);
                const double detA = std::abs(a * d - b * c);
                if (col1 < minScale || col1 > maxScale || col2 < minScale || col2 > maxScale) continue;
                const double aspect = (col1 > col2) ? (col1 / col2) : (col2 / col1);
                if (aspect > 1.25) continue;
                if (detA < 0.85 * col1 * col2) continue; // Reject shear > ~30 deg

                const double tx0 = u0 - (a * x0 + b * y0);
                const double ty0 = v0 - (c * x0 + d * y0);
                hypTrans = {a, b, tx0, c, d, ty0};
            } else {
                // Compute rigid 2D transform from the 3 triangle vertices
                double mrx = (rt.abc[0].x + rt.abc[1].x + rt.abc[2].x) / 3.0;
                double mry = (rt.abc[0].y + rt.abc[1].y + rt.abc[2].y) / 3.0;
                double mtx = (tt.abc[0].x + tt.abc[1].x + tt.abc[2].x) / 3.0;
                double mty = (tt.abc[0].y + tt.abc[1].y + tt.abc[2].y) / 3.0;

                double Sxx = 0, Sxy = 0, Syx = 0, Syy = 0;
                for (int c = 0; c < 3; ++c) {
                    double rx = rt.abc[c].x - mrx, ry = rt.abc[c].y - mry;
                    double tx = tt.abc[c].x - mtx, ty = tt.abc[c].y - mty;
                    Sxx += tx * rx; Sxy += tx * ry; Syx += ty * rx; Syy += ty * ry;
                }
                double th = std::atan2(Sxy - Syx, Sxx + Syy);
                double cosT = std::cos(th), sinT = std::sin(th);
                double tx0 = mrx - (mtx * cosT - mty * sinT);
                double ty0 = mry - (mty * cosT + mtx * sinT);

                // Verify triangle vertices fit tightly (rejects mirrored triangles)
                bool triOk = true;
                for (int c = 0; c < 3; ++c) {
                    double px = cosT * tt.abc[c].x - sinT * tt.abc[c].y + tx0;
                    double py = sinT * tt.abc[c].x + cosT * tt.abc[c].y + ty0;
                    double ex = rt.abc[c].x - px, ey = rt.abc[c].y - py;
                    if (ex * ex + ey * ey > verifyRadSq) { triOk = false; break; }
                }
                if (!triOk) continue;
                hypTrans = {cosT, -sinT, tx0, sinT, cosT, ty0};
            }

            evaluatedHyps++;

            // Score hypothesis against brightest stars
            int inlierCount = 0;
            for (size_t j = 0; j < tgtTriStars.size(); ++j) {
                const Star& ts = tgtTriStars[j];
                double px = hypTrans[0] * ts.x + hypTrans[1] * ts.y + hypTrans[2];
                double py = hypTrans[3] * ts.x + hypTrans[4] * ts.y + hypTrans[5];
                for (size_t rj = 0; rj < refTriStars.size(); ++rj) {
                    double ex = refTriStars[rj].x - px;
                    double ey = refTriStars[rj].y - py;
                    if (ex * ex + ey * ey < verifyRadSq) {
                        inlierCount++;
                        break;
                    }
                }
            }

            if (inlierCount > bestHypInliers) {
                bestHypInliers = inlierCount;
                bestHypTrans = hypTrans;
                if (bestHypInliers >= targetGoodMatches) {
                    return refineGlobally(bestHypTrans, std::max(matchTolerance * 2.5, 10.0));
                }
            }
        }
    }

    if (bestHypInliers >= 4) {
        return refineGlobally(bestHypTrans, std::max(matchTolerance * 2.5, 10.0));
    }

    return result;
}

} // namespace blastro
