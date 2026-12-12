# onyx 6.18: the 4.14 kernel's connectivity adapter (drivers/misc/mediatek/
# connectivity/common), built in there, as a module here.
ccflags-y += -I$(MTK_HDR)/include/mt-plat -I$(MTK_HDR)/include
ccflags-y += -I$(MTK_HDR)/base/power/include -I$(MTK_HDR)/base/power/include/clkbuf_v1
ccflags-y += -I$(MTK_HDR)/base/power/include/clkbuf_v1/mt8168
ccflags-y += -I$(MTK_HDR)/include/mt-plat/mt8168/include
obj-m += connadp.o
connadp-objs += common/connectivity_build_in_adapter.o
connadp-objs += common/wmt_build_in_adapter.o
