/*
 * BLastro - Astronomical Image Processing Software
 * Copyright (C) 2026 Benjamin Land
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#pragma once
#include <vector>
#include <array>
#include <utility>
#include <functional>

namespace blastro {
namespace MathUtils {

    // Solves A * x = B using Gaussian Elimination with partial pivoting
    std::vector<double> solveGaussianElimination(const std::vector<double>& A, const std::vector<double>& B, int m);

    // Solves A * x = B using Cholesky decomposition A = L * L^T
    std::vector<double> solveCholesky(const std::vector<double>& A, const std::vector<double>& B, int m);

    // Affine transformation matrices
    std::array<double, 6> multiplyAffine(const std::array<double, 6>& A, const std::array<double, 6>& B);
    std::array<double, 6> invertAffine(const std::array<double, 6>& T);
    std::pair<double, double> transformPoint(const std::array<double, 6>& T, double x, double y);
    // Center-oriented translation: shift of image center (cx, cy) under T.
    // Invariant to pure rotation and 180-deg meridian flips around the image center.
    // Falls back to (T[2], T[5]) when width <= 0 or height <= 0.
    std::pair<double, double> centerShift(const std::array<double, 6>& T, int width, int height);

    // Statistics
    double computeMedian(std::vector<double>& values);
    float computeMedian(std::vector<float>& values);
    
    double computeMAD(std::vector<double>& values);
    float computeMAD(std::vector<float>& values);
    
    // Rousseeuw Sn estimator (robust scale estimator). O(N^2) complexity, parallelized with OpenMP.
    double computeRousseeuwSn(const std::vector<double>& values);
    float computeRousseeuwSn(const std::vector<float>& values);

    // Estimate median and Sn of a float buffer (skipping NaNs), using sampling if requested.
    void estimateImageStats(const float* data, int numPixels, double& median, double& sn, int maxSamples = 2000);

    // Applies threshold-based shadow/highlight protection to a stretched GHS value.
    double applyGhsProtection(double val, double symmetryPoint, double shadowProtect, double highlightProtect, double stretched);

    // Nelder-Mead downhill simplex optimization
    struct NelderMeadResult {
        std::vector<double> x;
        double fun;
        bool success;
        int nit;
        int nfev;
    };
    NelderMeadResult nelderMead(std::function<double(const std::vector<double>&)> f,
                               const std::vector<double>& x0,
                               double tol = 1e-5,
                               int maxIter = 1000);

    // Monotone Cubic Spline (Fritsch-Carlson)
    struct MonotoneCubicSpline {
        std::vector<double> x;
        std::vector<double> y;
        std::vector<double> m;

        MonotoneCubicSpline() = default;
        MonotoneCubicSpline(const std::vector<double>& x_in, const std::vector<double>& y_in);
        double evaluate(double x_val) const;
    };

    // Computes a 1D Look-Up Table (size 65536) for fast curve evaluation
    std::vector<float> computeCurvesLUT(const std::vector<double>& x_in, const std::vector<double>& y_in);

} // namespace MathUtils
} // namespace blastro
