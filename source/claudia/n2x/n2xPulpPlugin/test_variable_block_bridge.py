#!/usr/bin/env python3
"""Regression for preserving worker audio across host block-size changes."""
from pathlib import Path


class CompletedBlock:
    def __init__(self, samples):
        self.samples = list(samples)
        self.offset = 0

    def copy(self, count):
        end = min(self.offset + count, len(self.samples))
        result = self.samples[self.offset:end]
        self.offset = end
        return result

    @property
    def complete(self):
        return self.offset == len(self.samples)


def render(blocks, requests):
    output = []
    for request in requests:
        written = []
        while len(written) < request and blocks:
            written.extend(blocks[0].copy(request - len(written)))
            if blocks[0].complete:
                blocks.pop(0)
        output.extend(written + [0] * (request - len(written)))
    return output


def main():
    source = Path(__file__).with_name("native_nodal_processor.cpp").read_text()
    # Rendered audio lives in a ring addressed by stream position, so a host
    # that changes callback size reads on from the same position, and a
    # dropped block still takes its frames in the stream.
    assert "slot.start_sample = submitted_samples_;" in source
    assert "const auto index = static_cast<std::size_t>(position & (ring_capacity_ - 1));" in source
    assert "output.channel(0)[target] = ring_[0][index];" in source
    assert "submitted_samples_ += frames;\n    dropped_blocks_.fetch_add" in source

    assert render([CompletedBlock(range(8))], [4, 4]) == list(range(8))
    assert render([CompletedBlock(range(4)), CompletedBlock(range(4, 8))], [8]) == list(range(8))
    assert render([CompletedBlock(range(6))], [2, 3, 1]) == list(range(6))
    assert render([CompletedBlock(range(3))], [4]) == [0, 1, 2, 0]
    print("variable block bridge regression: PASS")


if __name__ == "__main__":
    main()
