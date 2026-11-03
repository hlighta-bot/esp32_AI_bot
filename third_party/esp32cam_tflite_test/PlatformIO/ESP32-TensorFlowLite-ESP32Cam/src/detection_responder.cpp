/* Copyright 2019 The TensorFlow Authors. All Rights Reserved.

Licensed under the Apache License, Version 2.0 (the "License");
you may not use this file except in compliance with the License.
You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.
==============================================================================*/

#include "detection_responder.h"

// Minimal decision logic: person wins only when person_score is strictly
// greater than no_person_score. When scores are equal, the frame is treated
// as "no person" (conservative default). No absolute threshold is applied
// because the model output is quantized UINT8 whose scale/zero_point is only
// known at runtime; the class ordering is preserved through (x - zp) * scale
// for a positive scale, so the raw comparison is mathematically equivalent.
void RespondToDetection(tflite::ErrorReporter* error_reporter,
                        uint8_t person_score, uint8_t no_person_score) {
  const char* decision =
      (person_score > no_person_score) ? "PERSON" : "NO PERSON";
  error_reporter->Report(
      "Person score:%d No person score:%d -> %s",
      person_score,
      no_person_score,
      decision);
}
