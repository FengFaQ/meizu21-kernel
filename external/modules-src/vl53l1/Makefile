# vl53l1 (ST FlightSense VL53L1) rebuilt against the Meizu 6.1.25 tree.
obj-m := vl53l1.o
vl53l1-y := stmvl53l1_module.o stmvl53l1_module-i2c.o stmvl53l1_i2c.o \
	    stmvl53l1_log.o
vl53l1-y += src/vl53l1_api.o src/vl53l1_api_core.o src/vl53l1_api_strings.o \
	    src/vl53l1_error_strings.o src/vl53l1_core.o \
	    src/vl53l1_core_support.o src/vl53l1_register_funcs.o \
	    src/vl53l1_wait.o src/vl53l1_api_preset_modes.o \
	    src/vl53l1_api_calibration.o src/vl53l1_api_debug.o \
	    src/vl53l1_nvm.o src/vl53l1_nvm_debug.o src/vl53l1_silicon_core.o \
	    src/vl53l1_zone_presets.o src/vl53l1_uld_dmax.o \
	    src/vl53l1_uld_hist_algos_gen3.o src/vl53l1_uld_hist_algos_gen4.o \
	    src/vl53l1_uld_hist_core.o src/vl53l1_uld_hist_funcs.o \
	    src/vl53l1_uld_xtalk.o src/vl53l1_uld_sigma_estimate.o \
	    src/vl53l1_uld_platform_ipp.o

ccflags-y += -I$(src) -I$(src)/inc
ccflags-y += -Wno-misleading-indentation
