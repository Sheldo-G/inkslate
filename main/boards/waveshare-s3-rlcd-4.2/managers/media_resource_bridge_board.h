#ifndef __MEDIA_RESOURCE_BRIDGE_BOARD_H__
#define __MEDIA_RESOURCE_BRIDGE_BOARD_H__

// 板级媒体共享资源桥安装（工单 62 微轮 #2）。桥协议见 main/media_resource_bridge.h；
// 本板实现把推流路径（application.cc）绑定到 R1 建立的两个共享 seam：
//   - 解码器登记 → rlcd_media::SharedDecoderRegistrationInstance()
//     （managers/decoder_registry.h，引用计数+锁；设备 hooks = EspDecoderRegistryHooks）
//   - 输出租约   → rlcd_media::SharedOutputLease(audio, codec)
//     （managers/output_lease.h，refcount，最后释放者停 codec + 清 external）
// 在 CustomBoard 构造期调用一次（早于任何播放路径）；回调体内惰性解析
// Application/Board 单例（安装时不触碰，规避启动顺序耦合）。
namespace rlcd_media_shared {

void InstallBoardMediaBridges();

}  // namespace rlcd_media_shared

#endif  // __MEDIA_RESOURCE_BRIDGE_BOARD_H__
