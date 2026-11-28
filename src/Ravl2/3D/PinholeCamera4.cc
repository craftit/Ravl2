//
// Pinhole camera with OpenCV's standard lens distortion model.
//

#include "Ravl2/3D/PinholeCamera4.hh"

namespace Ravl2
{
  template class PinholeCamera4<float>;
  template class PinholeCamera4<double>;

  namespace
  {
    [[maybe_unused]] bool g_register1 = Ravl2::defaultConfigFactory().registerDirectType<PinholeCamera4<float>>("PinholeCamera4<float>");
    [[maybe_unused]] bool g_register2 = Ravl2::defaultConfigFactory().registerDirectType<PinholeCamera4<double>>("PinholeCamera4<double>");
  }// namespace
}// namespace Ravl2
