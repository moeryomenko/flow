include(CheckCXXSourceCompiles)
include(CMakePushCheckState)

cmake_push_check_state(RESET)
set(CMAKE_REQUIRED_LIBRARIES PkgConfig::FlowLiburing)
set(zcrx_interface_check "FLOW_URING_HAS_ZCRX_${uring_major}_${uring_minor}")
check_cxx_source_compiles([=[
  #include <liburing.h>
  int main() {
    io_uring_sqe sqe{};
    sqe.zcrx_ifq_idx = 0;
    io_uring_prep_rw(IORING_OP_RECV_ZC, &sqe, -1, nullptr, 0, 0);
    io_uring_zcrx_ifq_reg registration{};
    io_uring_region_desc region{};
    io_uring_zcrx_rqe refill{};
    io_uring_zcrx_cqe completion{};
    io_uring ring{};
    return io_uring_register_ifq(&ring, &registration) +
           sizeof(registration.offsets) + sizeof(registration.rx_buf_len) +
           sizeof(region.user_addr) + IORING_MEM_REGION_TYPE_USER + sizeof(refill.off) +
           sizeof(completion.off) +
           IORING_SETUP_CQE32 + (IORING_ZCRX_AREA_MASK >> IORING_ZCRX_AREA_SHIFT);
  }
]=] "${zcrx_interface_check}")
if(${zcrx_interface_check})
  check_cxx_source_compiles([=[
    #include <liburing.h>
    #include <linux/ethtool.h>
    #include <linux/sockios.h>
    #include <net/if.h>
    #include <sys/socket.h>
    int main() {
      io_uring ring{};
      ethtool_drvinfo identity{};
      return io_uring_get_events(&ring) + sizeof(identity.bus_info) +
             sizeof(identity.fw_version) + ETHTOOL_GRXRINGS + SIOCETHTOOL +
             SO_BINDTOIFINDEX + SO_NETNS_COOKIE + SO_COOKIE +
             IORING_SETUP_NO_SQARRAY + IFNAMSIZ;
    }
  ]=] FLOW_URING_HAS_ZCRX_NET_ABI)
endif()
cmake_pop_check_state()

set(FLOW_URING_HAS_ZCRX OFF)
if(${zcrx_interface_check} AND FLOW_URING_HAS_ZCRX_NET_ABI)
  set(FLOW_URING_HAS_ZCRX ON)
endif()
set_property(TARGET flow-linux-uring PROPERTY
  FLOW_URING_HAS_ZCRX "${FLOW_URING_HAS_ZCRX}")
target_compile_definitions(flow-linux-uring PRIVATE
  "FLOW_URING_HAS_ZCRX=$<BOOL:${FLOW_URING_HAS_ZCRX}>")
target_sources(flow-linux-uring PRIVATE profile.cpp)
if(FLOW_URING_HAS_ZCRX)
  target_sources(flow-linux-uring PRIVATE receive.cpp registration.cpp)
endif()
