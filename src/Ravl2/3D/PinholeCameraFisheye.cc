//
// Pinhole camera with OpenCV fisheye (Kannala-Brandt) lens model.
//

#include "Ravl2/3D/PinholeCameraFisheye.hh"

namespace Ravl2
{
  template class PinholeCameraFisheye<float>;
  template class PinholeCameraFisheye<double>;

  namespace
  {
    [[maybe_unused]] bool g_register1 = Ravl2::defaultConfigFactory().registerDirectType<PinholeCameraFisheye<float>>("PinholeCameraFisheye<float>");
    [[maybe_unused]] bool g_register2 = Ravl2::defaultConfigFactory().registerDirectType<PinholeCameraFisheye<double>>("PinholeCameraFisheye<double>");
  }// namespace
}// namespace Ravl2
