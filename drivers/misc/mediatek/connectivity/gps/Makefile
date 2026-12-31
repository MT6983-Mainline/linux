# SPDX-License-Identifier: GPL-2.0
# MediaTek MT6983 GPS Data Link v050 (built-in)

GPS_PLATFORM := v050
GPS_SRC := $(srctree)/drivers/misc/mediatek/connectivity/gps/data_link
CONNINFRA_SRC := $(srctree)/drivers/misc/mediatek/connectivity/conninfra
COMPAT_INC := $(srctree)/drivers/misc/mediatek/connectivity/compat/include

ccflags-y += -DMTK_GENERIC_HAL
ccflags-y += -DGPS_DL_HAS_CONNINFRA_DRV=1
ccflags-y += -DMTK_WCN_REMOVE_KERNEL_MODULE
ccflags-y += -Wno-unused-function -Wno-unused-variable -Wno-unused-but-set-variable -Wno-missing-prototypes -Wno-missing-declarations -Wno-format

ccflags-y += -I$(GPS_SRC)/plat/$(GPS_PLATFORM)
ccflags-y += -I$(GPS_SRC)/plat/$(GPS_PLATFORM)/inc
ccflags-y += -I$(GPS_SRC)/plat/$(GPS_PLATFORM)/hw/inc
ccflags-y += -I$(CONNINFRA_SRC)/include
ccflags-y += -I$(CONNINFRA_SRC)/debug_utility/metlog
ccflags-y += -I$(CONNINFRA_SRC)/debug_utility/include
ccflags-y += -I$(COMPAT_INC)
ccflags-y += -I$(GPS_SRC)/inc
ccflags-y += -I$(GPS_SRC)/linux/inc
ccflags-y += -I$(GPS_SRC)/link/inc
ccflags-y += -I$(GPS_SRC)/lib/inc
ccflags-y += -I$(GPS_SRC)/hal/inc
ccflags-y += -I$(GPS_SRC)/hw/inc

obj-$(CONFIG_MTK_GPS_SUPPORT) += gps_drv_dl_v050.o

gps_drv_dl_v050-y += data_link/gps_dl_context.o
gps_drv_dl_v050-y += data_link/gps_dl_module.o
gps_drv_dl_v050-y += data_link/lib/gps_dl_dma_buf.o
gps_drv_dl_v050-y += data_link/lib/gps_dl_lib_misc.o
gps_drv_dl_v050-y += data_link/lib/gps_dl_hist_rec.o
gps_drv_dl_v050-y += data_link/lib/gps_dl_hist_rec2.o
gps_drv_dl_v050-y += data_link/lib/gps_dl_time_tick.o
gps_drv_dl_v050-y += data_link/lib/gps_dl_name_list.o

gps_drv_dl_v050-y += data_link/hw/gps_dl_hw_conn_infra.o
gps_drv_dl_v050-y += data_link/hw/gps_dl_hw_semaphore.o
gps_drv_dl_v050-y += data_link/hw/gps_dl_hw_bgf.o
gps_drv_dl_v050-y += data_link/hw/gps_dl_hw_gps.o
gps_drv_dl_v050-y += data_link/hw/gps_dl_hw_power_ctrl.o
gps_drv_dl_v050-y += data_link/hw/gps_dl_hw_usrt_apb.o
gps_drv_dl_v050-y += data_link/hw/gps_dl_hw_util.o

gps_drv_dl_v050-y += data_link/hal/gps_dl_hal.o
gps_drv_dl_v050-y += data_link/hal/gps_dl_hal_util.o
gps_drv_dl_v050-y += data_link/hal/gps_dsp_fsm.o
gps_drv_dl_v050-y += data_link/hal/gps_dl_power_ctrl.o
gps_drv_dl_v050-y += data_link/hal/gps_dl_isr.o
gps_drv_dl_v050-y += data_link/hal/gps_dl_dma.o
gps_drv_dl_v050-y += data_link/hal/gps_dl_mcub.o
gps_drv_dl_v050-y += data_link/hal/gps_dl_zbus.o
gps_drv_dl_v050-y += data_link/hal/gps_dl_conn_infra.o
gps_drv_dl_v050-y += data_link/hal/gps_dl_hal_met2_0.o

gps_drv_dl_v050-y += data_link/link/gps_dl_link_event_proc.o
gps_drv_dl_v050-y += data_link/link/gps_dl_link_hal_ctrl.o
gps_drv_dl_v050-y += data_link/link/gps_dl_link_irq_ctrl.o
gps_drv_dl_v050-y += data_link/link/gps_dl_link_state.o
gps_drv_dl_v050-y += data_link/link/gps_dl_link_sync.o
gps_drv_dl_v050-y += data_link/link/gps_dl_link_util.o
gps_drv_dl_v050-y += data_link/link/gps_dl_subsys_reset.o
gps_drv_dl_v050-y += data_link/gps_each_link.o

gps_drv_dl_v050-y += data_link/linux/gps_data_link_devices.o
gps_drv_dl_v050-y += data_link/linux/gps_each_device.o
gps_drv_dl_v050-y += data_link/linux/gps_dl_linux.o
gps_drv_dl_v050-y += data_link/linux/gps_dl_linux_plat_drv.o
gps_drv_dl_v050-y += data_link/linux/gps_dl_linux_reserved_mem.o
gps_drv_dl_v050-y += data_link/linux/gps_dl_emi.o
gps_drv_dl_v050-y += data_link/linux/gps_dl_ctrld.o
gps_drv_dl_v050-y += data_link/linux/gps_dl_procfs.o
gps_drv_dl_v050-y += data_link/linux/gps_dl_osal.o

gps_drv_dl_v050-y += data_link/plat/v050/gps_dl_hw_dep_bgf.o
gps_drv_dl_v050-y += data_link/plat/v050/gps_dl_hw_dep_gps.o
gps_drv_dl_v050-y += data_link/plat/v050/gps_dl_hw_dep_debug.o
gps_drv_dl_v050-y += data_link/plat/v050/gps_dl_hw_dep_met2_0.o
