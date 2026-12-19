// Sample workload for simd-lens. Each kernel exercises a different vectorizer
// outcome; build it with the "clang", "icx" (Windows) or "icpx" (Linux) preset
// and open this file in VS Code with the simd-lens extension.
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <vector>

// Vectorized: unit stride, no aliasing.
void saxpy(float* __restrict y, const float* __restrict x, float a, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        y[i] = a * x[i] + y[i];
    }
}

// Missed: indirect store may alias the loads.
void scatter_add(float* y, const float* x, const int* idx, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        y[idx[i]] += x[i];
    }
}

// Missed: data-dependent early exit makes the trip count unknown.
std::size_t find_first_above(const float* x, std::size_t n, float limit) {
    std::size_t i = 0;
    while (i < n) {
        if (x[i] > limit) break;
        ++i;
    }
    return i;
}

// Missed: loop-carried dependence (prefix sum).
void prefix_sum(float* x, std::size_t n) {
    for (std::size_t i = 1; i < n; ++i) {
        x[i] += x[i - 1];
    }
}

// Partial: the float instance vectorizes, the Opaque instance cannot
// because its operator+= is an opaque call.
struct Opaque {
    float v;
};
[[gnu::noinline]] Opaque& operator+=(Opaque& a, const Opaque& b) {
    a.v += b.v;
    return a;
}

template <class T>
void accumulate(T* __restrict out, const T* __restrict in, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        out[i] += in[i];
    }
}
template void accumulate<float>(float* __restrict, const float* __restrict, std::size_t);
template void accumulate<Opaque>(Opaque* __restrict, const Opaque* __restrict, std::size_t);

// SLP: straight-line code packed into one vector operation.
void scale4(double* __restrict r, const double* __restrict p, const double* __restrict q) {
    r[0] = p[0] * q[0] + 1.0;
    r[1] = p[1] * q[1] + 1.0;
    r[2] = p[2] * q[2] + 1.0;
    r[3] = p[3] * q[3] + 1.0;
}

int main() {
    constexpr std::size_t n = 1 << 20;
    constexpr int reps = 200;
    std::vector<float> x(n, 1.0f), y(n, 2.0f);
    std::vector<int> idx(n);
    for (std::size_t i = 0; i < n; ++i) idx[i] = static_cast<int>((i * 7919) % n);
    std::vector<Opaque> ox(n, Opaque{1.0f}), oy(n, Opaque{2.0f});
    double r[4], p[4] = {1, 2, 3, 4}, q[4] = {5, 6, 7, 8};

    const auto start = std::chrono::steady_clock::now();
    for (int k = 0; k < reps; ++k) {
        saxpy(y.data(), x.data(), 0.5f, n);
        scatter_add(y.data(), x.data(), idx.data(), n);
        prefix_sum(x.data(), n / 16);
        accumulate(y.data(), x.data(), n);
        accumulate(oy.data(), ox.data(), n / 4);
        scale4(r, p, q);
    }
    const std::size_t pos = find_first_above(y.data(), n, 1e30f);
    const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start);
    // oy is printed so that the Opaque loop is not removed as dead code.
    std::printf("done in %.1f ms (checksum %g, %g, %zu, %g)\n", ms.count(), static_cast<double>(y[n / 2]),
                static_cast<double>(oy[n / 2].v), pos, r[3]);
    return 0;
}
