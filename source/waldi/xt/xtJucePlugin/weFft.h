#pragma once

#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace xtJucePlugin
{
	// Fast Fourier transform of a power-of-two size for the wave editor's spectrum (128 points).
	// Forward: X[k] = sum x[n] e^(-2 pi i k n / N), unscaled. Inverse: x[n] = 1/N sum X[k] e^(+2 pi i k n / N),
	// so that inverse(forward(x)) == x. The input is left as it is.
	class Fft
	{
	public:
		using Complex = std::complex<float>;

		explicit Fft(const uint32_t _order) : m_size(static_cast<size_t>(1) << _order), m_order(_order), m_twiddles(m_size / 2 + 1), m_bitReverse(m_size)
		{
			constexpr double pi = 3.14159265358979323846;
			for (size_t i = 0; i < m_twiddles.size(); ++i)
			{
				const auto a = -2.0 * pi * static_cast<double>(i) / static_cast<double>(m_size);
				m_twiddles[i] = std::complex<double>(std::cos(a), std::sin(a));
			}
			for (size_t i = 0; i < m_size; ++i)
			{
				size_t r = 0;
				for (uint32_t b = 0; b < _order; ++b)
				{
					if (i & (static_cast<size_t>(1) << b))
						r |= static_cast<size_t>(1) << (_order - 1 - b);
				}
				m_bitReverse[i] = r;
			}
		}

		size_t getSize() const { return m_size; }

		void perform(const Complex* _input, Complex* _output, const bool _inverse) const
		{
			std::vector<std::complex<double>> a(m_size);

			for (size_t i = 0; i < m_size; ++i)
				a[m_bitReverse[i]] = std::complex<double>(_input[i].real(), _input[i].imag());

			for (size_t len = 2; len <= m_size; len <<= 1)
			{
				const size_t half = len >> 1;
				const size_t step = m_size / len;

				for (size_t base = 0; base < m_size; base += len)
				{
					for (size_t k = 0; k < half; ++k)
					{
						auto w = m_twiddles[k * step];
						if (_inverse)
							w = std::conj(w);

						const auto u = a[base + k];
						const auto v = a[base + k + half] * w;
						a[base + k] = u + v;
						a[base + k + half] = u - v;
					}
				}
			}

			const double scale = _inverse ? 1.0 / static_cast<double>(m_size) : 1.0;

			for (size_t i = 0; i < m_size; ++i)
				_output[i] = Complex(static_cast<float>(a[i].real() * scale), static_cast<float>(a[i].imag() * scale));
		}

	private:
		size_t m_size;
		uint32_t m_order;
		std::vector<std::complex<double>> m_twiddles;
		std::vector<size_t> m_bitReverse;
	};
}
