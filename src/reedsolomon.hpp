// Reed-Solomon decoder over GF(256) (primitive polynomial 0x11D) with erasure support.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>

namespace qrscan {

// Decodes one RS block in place.
//  data        : n codewords, data[0] is the first transmitted (highest degree) codeword
//  ecCount     : number of error-correction codewords (generator roots alpha^0..alpha^(ec-1))
//  erasures    : indices (0..n-1) of codewords flagged as unreliable, may be null
//  maxErrata   : upper bound for 2*errors + erasures that will be accepted (<= ecCount)
// Returns the number of codewords changed, or -1 if the block is uncorrectable.
int rsDecode(uint8_t* data, int n, int ecCount, const int* erasures, int numErasures,
             int maxErrata);

// Encodes: computes ecCount parity bytes for k data bytes (used by tests).
void rsEncode(const uint8_t* data, int k, int ecCount, uint8_t* parity);

}  // namespace qrscan
