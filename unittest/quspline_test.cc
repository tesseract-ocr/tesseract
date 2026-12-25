// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "quspline.h"

#include "include_gunit.h"

namespace tesseract {

// Returns the value at x of a spline for points whose last segment starts
// after the last point. The segment boundaries and the points are those of
// the test case of OSS-Fuzz issue 591595917. The arrays with the points have
// one more element than there are points. The spline must not depend on it.
static double LastSegmentY(int unused, double x) {
  int xstarts[] = {-310, -279, -246, -237, -208, -155, -113, -70, -21, -21};
  int xpts[] = {-309, -251, -242, -234, -184,  -128,
                -100, -61,  -22,  -22,  unused};
  int ypts[] = {-159, -156, -159, -156, -159,  -155,
                -159, -155, -143, -155, unused};
  QSPLINE spline(xstarts, 9, xpts, ypts, 10, 2);
  return spline.y(x);
}

// The constructor used the element after the last point for a segment which
// starts after the last point.
TEST(QSplineTest, SegmentAfterLastPoint) {
  // -21 is in the last segment, -22 in the one before it.
  EXPECT_EQ(LastSegmentY(1000, -21), LastSegmentY(-1000, -21));
  EXPECT_EQ(LastSegmentY(1000, -22), LastSegmentY(-1000, -22));
}

// The points are on the parabola y = (x - 50)^2 / 25, so a quadratic spline
// must go through all of them.
TEST(QSplineTest, FitsParabola) {
  int xstarts[] = {0, 101};
  int xpts[] = {0, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100};
  int ypts[] = {100, 64, 36, 16, 4, 0, 4, 16, 36, 64, 100};
  QSPLINE spline(xstarts, 1, xpts, ypts, 11, 2);
  for (int i = 0; i < 11; ++i) {
    EXPECT_NEAR(ypts[i], spline.y(xpts[i]), 1e-3) << "x=" << xpts[i];
  }
}

} // namespace tesseract
