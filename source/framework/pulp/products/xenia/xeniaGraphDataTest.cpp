// The wave editor's spectrum (xtJucePlugin Fft and GraphData): the transform against a direct sum, the inverse as
// the exact reverse of the forward, and GraphData's frequency and phase edits against an independent reconstruction.

#include "xtJucePlugin/weFft.h"
#include "xtJucePlugin/weGraphData.h"

#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdint>
#include <random>
#include <vector>

namespace
{
	int g_failures = 0;

#define CHECK(cond, ...) do { if(!(cond)) { ++g_failures; std::printf("FAIL line %d: %s ", __LINE__, #cond); std::printf(__VA_ARGS__); std::printf("\n"); } } while(0)

	constexpr double pi = 3.14159265358979323846;
	constexpr size_t N = 128;

	// X[k] = sum x[n] e^(-+ 2 pi i k n / N), in double
	std::vector<std::complex<double>> directDft(const std::vector<std::complex<double>>& _x, const bool _inverse)
	{
		std::vector<std::complex<double>> r(N);
		for (size_t k = 0; k < N; ++k)
		{
			std::complex<double> sum = 0;
			for (size_t n = 0; n < N; ++n)
			{
				const auto a = (_inverse ? 2.0 : -2.0) * pi * static_cast<double>((k * n) % N) / static_cast<double>(N);
				sum += _x[n] * std::complex<double>(std::cos(a), std::sin(a));
			}
			r[k] = _inverse ? sum / static_cast<double>(N) : sum;
		}
		return r;
	}

	void fftAgainstDirectSum()
	{
		std::mt19937 rng(7);
		std::uniform_real_distribution<float> dist(-1.0f, 1.0f);

		for (int round = 0; round < 50; ++round)
		{
			std::vector<xtJucePlugin::Fft::Complex> in(N), fwd(N), back(N);
			std::vector<std::complex<double>> ref(N);
			for (size_t i = 0; i < N; ++i)
			{
				in[i] = {dist(rng), dist(rng)};
				ref[i] = {in[i].real(), in[i].imag()};
			}
			const xtJucePlugin::Fft fft(7);
			CHECK(fft.getSize() == N, "size %zu", fft.getSize());

			fft.perform(in.data(), fwd.data(), false);
			const auto refFwd = directDft(ref, false);
			const auto refInv = directDft(ref, true);
			std::vector<xtJucePlugin::Fft::Complex> inv(N);
			fft.perform(in.data(), inv.data(), true);

			double worstFwd = 0, worstInv = 0, worstRound = 0;
			for (size_t i = 0; i < N; ++i)
			{
				worstFwd = std::max(worstFwd, std::abs(std::complex<double>(fwd[i].real(), fwd[i].imag()) - refFwd[i]));
				worstInv = std::max(worstInv, std::abs(std::complex<double>(inv[i].real(), inv[i].imag()) - refInv[i]));
			}
			fft.perform(fwd.data(), back.data(), true);
			for (size_t i = 0; i < N; ++i)
				worstRound = std::max(worstRound, static_cast<double>(std::abs(back[i] - in[i])));

			CHECK(worstFwd < 1e-4, "forward differs from the direct sum by %g", worstFwd);
			CHECK(worstInv < 1e-6, "inverse differs from the direct sum by %g", worstInv);
			CHECK(worstRound < 1e-5, "inverse(forward(x)) differs from x by %g", worstRound);
		}
	}

	void graphDataEdits()
	{
		std::mt19937 rng(11);
		for (int round = 0; round < 20; ++round)
		{
			xt::WaveData wave{};
			for (auto& s : wave)
				s = static_cast<int8_t>(static_cast<int>(rng() % 255) - 127);

			xtJucePlugin::GraphData g;
			g.set(wave);

			// set(): the time data is the wave over 128, the spectrum is its forward transform scaled 1/(N/2)
			std::vector<std::complex<double>> x(N);
			for (size_t i = 0; i < N; ++i)
				x[i] = {static_cast<double>(wave[i]) / 128.0, 0.0};
			const auto spectrum = directDft(x, false);
			for (size_t i = 0; i < N / 2; ++i)
			{
				const auto c = spectrum[i];
				CHECK(std::abs(static_cast<double>(g.getFrequencies()[i]) - std::abs(c) / (N / 2)) < 1e-4, "frequency %zu", i);
				if (std::abs(c) > 1e-3)
					CHECK(std::abs(static_cast<double>(g.getPhases()[i]) - std::arg(c) / pi) < 1e-3 || std::abs(std::abs(static_cast<double>(g.getPhases()[i]) - std::arg(c) / pi) - 2.0) < 1e-3, "phase %zu", i);
			}

			// setFreq() rebuilds the time data from the spectrum with bins 1..63 mirrored as the conjugates into 127..65,
			// bin 64 left as the last forward transform's input had it (the time sample 64)
			const uint32_t bin = 1 + static_cast<uint32_t>(rng() % 63);
			const float newFreq = 0.05f + static_cast<float>(rng() % 100) / 400.0f;
			const auto freqs = g.getFrequencies();
			const auto phases = g.getPhases();
			const auto stale = x[64];

			g.setFreq(bin, newFreq);

			std::vector<std::complex<double>> s(N);
			for (size_t i = 0; i < N / 2; ++i)
			{
				const double f = i == bin ? newFreq : freqs[i];
				const double re = std::cos(phases[i] * pi) * (N / 2) * f;
				const double im = std::sin(phases[i] * pi) * (N / 2) * f;
				s[i] = {re, im};
				if (i)
					s[N - i] = {re, -im};
			}
			s[64] = stale;
			const auto expected = directDft(s, true);
			double worst = 0;
			for (size_t i = 0; i < N; ++i)
				worst = std::max(worst, std::abs(static_cast<double>(g.getData()[i]) - expected[i].real()));
			CHECK(worst < 1e-4, "setFreq: the time data differs from the independent reconstruction by %g", worst);
		}
	}
}

int main()
{
	fftAgainstDirectSum();
	graphDataEdits();
	std::printf(g_failures ? "FAILED: %d\n" : "OK\n", g_failures);
	return g_failures ? 1 : 0;
}
