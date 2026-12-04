#include "contracts.h"

#include <math.h>

float SinIntegral(float A, float B, float e) {
    if (!isfinite(A) || !isfinite(B) || !isfinite(e) || e <= 0.0f)
        return NAN;

    double left = fmin(A, B);
    double end = fmax(A, B);
    double sum = 0.0;

    while (left < end) {
        double right = fmin(left + e, end);
        if (right <= left)
            return NAN;
        double width = right - left;
        sum += width * (sin(left) + sin(right)) / 2.0;
        left = right;
    }
    return (float)(A <= B ? sum : -sum);
}

float Pi(int K) {
    if (K <= 0)
        return NAN;

    double product = 1.0;
    for (int i = 0; i < K; ++i) {
        double t = 2.0 * (i + 1);
        product *= (t / (t - 1.0)) * (t / (t + 1.0));
    }
    return (float)(2.0 * product);
}
