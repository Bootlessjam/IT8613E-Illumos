/*
 * it87.c - ITE IT8613E Hardware Monitoring Driver for OmniOS/illumos
 *
 * This driver provides:
 * - Temperature monitoring via ksensor framework
 * - Voltage monitoring via ksensor framework  
 * - Fan speed (RPM) monitoring and control via ioctl
 * - PWM (fan speed) control via ioctl
 *
 * Copyright 2026
 * Licensed under CDDL
 */

#include <sys/types.h>
#include <sys/conf.h>
#include <sys/ddi.h>
#include <sys/sunddi.h>
#include <sys/modctl.h>
#include <sys/stat.h>
#include <sys/cmn_err.h>
#include <sys/ddi_impldefs.h>
#include <sys/file.h>
#include <sys/errno.h>
#include <sys/open.h>
#include <sys/cred.h>
#include <sys/sensors.h>

#define DRIVER_NAME "it87"
#define DRIVER_VERSION "1.0"

/* Super I/O registers */
#define REG_2E          0x2e
#define REG_2F          0x2f
#define DEV             0x07
#define PME             0x04
#define DEVID           0x20
#define IT87_BASE_REG   0x60
#define IT87_ACT_REG    0x30
#define IT8613E_DEVID   0x8613

/* Hardware monitoring registers */
#define IT87_EC_OFFSET       5
#define IT87_ADDR_REG_OFFSET 0
#define IT87_DATA_REG_OFFSET 1

/* Temperature registers */
#define IT87_REG_TEMP1      0x29
#define IT87_REG_TEMP2      0x2a
#define IT87_REG_TEMP3      0x2b

/* Voltage registers */
#define IT87_REG_VIN0       0x20
#define IT87_REG_VIN1       0x21
#define IT87_REG_VIN2       0x22
#define IT87_REG_VIN3       0x23
#define IT87_REG_VIN4       0x24
#define IT87_REG_VIN5       0x25
#define IT87_REG_VIN6       0x26
#define IT87_REG_VIN7       0x27
#define IT87_REG_VIN8       0x28
#define IT87_REG_VIN9       0x2f

/* Fan tachometer registers */
#define IT87_REG_FAN1_LSB   0x0d
#define IT87_REG_FAN1_MSB   0x18
#define IT87_REG_FAN2_LSB   0x0e
#define IT87_REG_FAN2_MSB   0x19
#define IT87_REG_FAN3_LSB   0x0f
#define IT87_REG_FAN3_MSB   0x1a
#define IT87_REG_FAN4_LSB   0x80
#define IT87_REG_FAN4_MSB   0x81
#define IT87_REG_FAN5_LSB   0x82
#define IT87_REG_FAN5_MSB   0x83

/* PWM registers */
#define IT87_REG_PWM1       0x15
#define IT87_REG_PWM2       0x16
#define IT87_REG_PWM3       0x17
#define IT87_REG_PWM4       0x7f
#define IT87_REG_PWM5       0xa7
#define IT87_REG_PWM1_DUTY  0x63
#define IT87_REG_PWM2_DUTY  0x6b
#define IT87_REG_PWM3_DUTY  0x73
#define IT87_REG_PWM4_DUTY  0x7b
#define IT87_REG_PWM5_DUTY  0xa3
#define IT87_PWM_AUTO_MODE  0x80

/* Number of sensors */
#define NUM_TEMPS    2
#define NUM_VOLTAGES 10
#define NUM_FANS     2
#define NUM_PWMS     2

/* ioctl commands */
#define IT8613E_IOC        ('I' << 8)
#define IT8613E_GET_FAN    (IT8613E_IOC | 0x01)
#define IT8613E_GET_PWM    (IT8613E_IOC | 0x02)
#define IT8613E_SET_PWM    (IT8613E_IOC | 0x03)
#define IT8613E_SET_MODE   (IT8613E_IOC | 0x04)
#define IT8613E_GET_INFO   (IT8613E_IOC | 0x05)

static const uint8_t pwm_ctrl[] = {
			IT87_REG_PWM2, IT87_REG_PWM3
		};
		static const uint8_t pwm_duty[] = {
			IT87_REG_PWM2_DUTY, IT87_REG_PWM3_DUTY
		};

/* ioctl structures */
typedef struct {
	uint8_t fan_num;      /* 1-5 */
	uint16_t rpm;
} it87_fan_t;

typedef struct {
	uint8_t pwm_num;      /* 1-5 */
	uint8_t duty;         /* 0-255 */
	uint8_t mode;         /* 0=manual, 1=auto */
} it87_pwm_t;

typedef struct {
	uint16_t chip_id;
	uint8_t num_fans;
	uint8_t num_pwms;
	uint8_t num_temps;
	uint8_t num_voltages;
} it87_info_t;

/* Driver state */
typedef struct {
	dev_info_t *dip;
	kmutex_t mutex;
	
	/* Hardware access */
	int hwm_addr_reg;
	int hwm_data_reg;
	
	/* Fault management */
	int fm_caps;
	
	/* ksensor handles */
	id_t temp_sensors[NUM_TEMPS];
	id_t voltage_sensors[NUM_VOLTAGES];
	
	/* Saved PWM state for restoration */
	uint8_t saved_pwm_ctrl[NUM_PWMS];
	uint8_t saved_pwm_duty[NUM_PWMS];
	
	/* Device state */
	boolean_t attached;
} it87_state_t;

static void *it87_state_head;

/*
 * Hardware access functions
 */

static void
superio_enter(void)
{
	outb(REG_2E, 0x87);
	outb(REG_2E, 0x01);
	outb(REG_2E, 0x55);
	outb(REG_2E, 0x55);
}

static void
superio_exit(void)
{
	outb(REG_2E, 0x02);
	outb(REG_2F, 0x02);
}

static uint8_t
superio_inb(uint8_t reg)
{
	outb(REG_2E, reg);
	return inb(REG_2F);
}

static void
superio_outb(uint8_t reg, uint8_t val)
{
	outb(REG_2E, reg);
	outb(REG_2F, val);
}

static void
superio_select(uint8_t ldn)
{
	superio_outb(DEV, ldn);
}

static uint8_t
hwm_read(it87_state_t *state, uint8_t reg)
{
	outb(state->hwm_addr_reg, reg);
	return inb(state->hwm_data_reg);
}

static void
hwm_write(it87_state_t *state, uint8_t reg, uint8_t val)
{
	outb(state->hwm_addr_reg, reg);
	outb(state->hwm_data_reg, val);
}

/*
 * Sensor reading functions
 */

static int
read_temp_raw(it87_state_t *state, uint8_t reg)
{
	return (int)hwm_read(state, reg);
}

static int
read_voltage_raw(it87_state_t *state, uint8_t reg, int multiplier)
{
	uint8_t raw = hwm_read(state, reg);
	return raw * 11 * multiplier;  /* 11mV per LSB ? */
}

static uint16_t
read_fan_rpm(it87_state_t *state, uint8_t lsb_reg, uint8_t msb_reg)
{
	uint8_t lsb = hwm_read(state, lsb_reg);
	uint8_t msb = hwm_read(state, msb_reg);
	uint16_t raw = lsb | (msb << 8);
	
	if (raw == 0xffff || raw == 0)
		return 0;
	
	return (uint16_t)(1350000 / (raw * 2));
}

static uint8_t
read_pwm_duty(it87_state_t *state, uint8_t duty_reg)
{
	return hwm_read(state, duty_reg);
}

static uint8_t
read_pwm_mode(it87_state_t *state, uint8_t ctrl_reg)
{
	uint8_t ctrl = hwm_read(state, ctrl_reg);
	return (ctrl & IT87_PWM_AUTO_MODE) ? 1 : 0;  /* 1=auto, 0=manual */
}

/*
 * ksensor callbacks
 */

static int
it87_temp_kind(void *arg, sensor_ioctl_kind_t *kind)
{
	kind->sik_kind = SENSOR_KIND_TEMPERATURE;
	return (0);
}

static int
it87_voltage_kind(void *arg, sensor_ioctl_kind_t *kind)
{
	kind->sik_kind = SENSOR_KIND_VOLTAGE;
	return (0);
}

static int
it87_temp_read(void *arg, sensor_ioctl_scalar_t *scalar)
{
	it87_state_t *state;
	int sensor_num = (int)(uintptr_t)arg;
	uint8_t reg;
	int temp;
	
	state = ddi_get_soft_state(it87_state_head, 0);
	if (state == NULL || !state->attached)
		return (ENXIO);
	
	reg = IT87_REG_TEMP2 + sensor_num;
	
	mutex_enter(&state->mutex);
	temp = read_temp_raw(state, reg);
	mutex_exit(&state->mutex);
	
	/* Convert to microKelvin (ksensor standard) */
	scalar->sis_unit = SENSOR_UNIT_CELSIUS;
	scalar->sis_value = temp;
	
	return (0);
}

static int
it87_voltage_read(void *arg, sensor_ioctl_scalar_t *scalar)
{
	it87_state_t *state;
	int sensor_num = (int)(uintptr_t)arg;
	uint8_t reg;
	int mv, multiplier;
	
	state = ddi_get_soft_state(it87_state_head, 0);
	if (state == NULL || !state->attached)
		return (ENXIO);
	
	/* Register and multiplier lookup */
	static const uint8_t regs[] = {
		IT87_REG_VIN0, IT87_REG_VIN1, IT87_REG_VIN2,
		IT87_REG_VIN3, IT87_REG_VIN4, IT87_REG_VIN5, IT87_REG_VIN6, IT87_REG_VIN7, IT87_REG_VIN8, IT87_REG_VIN9
	};
	static const int multipliers[] = { 1, 1, 1, 1, 1, 1, 1, 1, 1 };
	
	if (sensor_num >= NUM_VOLTAGES)
		return (EINVAL);
	
	reg = regs[sensor_num];
	multiplier = multipliers[sensor_num];
	
	mutex_enter(&state->mutex);
	mv = read_voltage_raw(state, reg, multiplier);
	mutex_exit(&state->mutex);
	
	/* Convert to microvolts (ksensor standard) */
	scalar->sis_unit = SENSOR_UNIT_VOLTS;
	scalar->sis_value = mv * 1000;  /* mV to uV */
	
	return (0);
}

static const ksensor_ops_t it87_temp_ops = {
	.kso_kind = it87_temp_kind,
	.kso_scalar = it87_temp_read
};

static const ksensor_ops_t it87_voltage_ops = {
	.kso_kind = it87_voltage_kind,
	.kso_scalar = it87_voltage_read
};

/*
 * Character device operations (for ioctl)
 */

static int
it87_open(dev_t *devp, int flag, int otyp, cred_t *credp)
{
	if (otyp != OTYP_CHR)
		return (EINVAL);
	
	return (0);
}

static int
it87_close(dev_t dev, int flag, int otyp, cred_t *credp)
{
	return (0);
}

static int
it87_ioctl(dev_t dev, int cmd, intptr_t arg, int mode,
    cred_t *credp, int *rvalp)
{
	it87_state_t *state;
	it87_fan_t fan_data;
	it87_pwm_t pwm_data;
	it87_info_t info;
	int err = 0;
	
	state = ddi_get_soft_state(it87_state_head, getminor(dev));
	if (state == NULL || !state->attached)
		return (ENXIO);
	
	switch (cmd) {
	case IT8613E_GET_FAN:
		if (ddi_copyin((void *)arg, &fan_data, sizeof(fan_data), mode))
			return (EFAULT);
		
		if (fan_data.fan_num < 1 || fan_data.fan_num > NUM_FANS)
			return (EINVAL);
		
		/* Read fan RPM */
		static const uint8_t fan_lsb[] = {
			IT87_REG_FAN2_LSB, IT87_REG_FAN3_LSB
		};
		static const uint8_t fan_msb[] = {
			IT87_REG_FAN2_MSB, IT87_REG_FAN3_MSB
		};
		
		mutex_enter(&state->mutex);
		fan_data.rpm = read_fan_rpm(state, 
		    fan_lsb[fan_data.fan_num - 1],
		    fan_msb[fan_data.fan_num - 1]);
		mutex_exit(&state->mutex);
		
		if (ddi_copyout(&fan_data, (void *)arg, sizeof(fan_data), mode))
			return (EFAULT);
		break;
	
	case IT8613E_GET_PWM:
		if (ddi_copyin((void *)arg, &pwm_data, sizeof(pwm_data), mode))
			return (EFAULT);
		
		if (pwm_data.pwm_num < 1 || pwm_data.pwm_num > NUM_PWMS)
			return (EINVAL);
		
		/* Read PWM duty and mode */
		static const uint8_t pwm_ctrl[] = {
			IT87_REG_PWM2, IT87_REG_PWM3
		};
		static const uint8_t pwm_duty[] = {
			IT87_REG_PWM2_DUTY, IT87_REG_PWM3_DUTY
		};
		
		mutex_enter(&state->mutex);
		pwm_data.duty = read_pwm_duty(state, pwm_duty[pwm_data.pwm_num - 1]);
		pwm_data.mode = read_pwm_mode(state, pwm_ctrl[pwm_data.pwm_num - 1]);
		mutex_exit(&state->mutex);
		
		if (ddi_copyout(&pwm_data, (void *)arg, sizeof(pwm_data), mode))
			return (EFAULT);
		break;
	
	case IT8613E_SET_PWM:
		/* Require write permission */
		if (!(mode & FWRITE))
			return (EPERM);
		
		if (ddi_copyin((void *)arg, &pwm_data, sizeof(pwm_data), mode))
			return (EFAULT);
		
		if (pwm_data.pwm_num < 1 || pwm_data.pwm_num > NUM_PWMS)
			return (EINVAL);
		
		/* Set PWM to manual mode with specified duty */
		mutex_enter(&state->mutex);
		{
			uint8_t ctrl_reg = pwm_ctrl[pwm_data.pwm_num - 1];
			uint8_t duty_reg = pwm_duty[pwm_data.pwm_num - 1];
			uint8_t ctrl_val = pwm_data.duty & 0x7f;  /* Manual mode */
			
			hwm_write(state, ctrl_reg, ctrl_val);
			hwm_write(state, duty_reg, pwm_data.duty);
		}
		mutex_exit(&state->mutex);
		
		cmn_err(CE_NOTE, DRIVER_NAME ": PWM%d set to %d/255 (%d%%)",
		    pwm_data.pwm_num, pwm_data.duty, (pwm_data.duty * 100) / 255);
		break;
	
	case IT8613E_SET_MODE:
		/* Require write permission */
		if (!(mode & FWRITE))
			return (EPERM);
		
		if (ddi_copyin((void *)arg, &pwm_data, sizeof(pwm_data), mode))
			return (EFAULT);
		
		if (pwm_data.pwm_num < 1 || pwm_data.pwm_num > NUM_PWMS)
			return (EINVAL);
		
		/* Restore to automatic or set manual */
		mutex_enter(&state->mutex);
		{
			uint8_t ctrl_reg = pwm_ctrl[pwm_data.pwm_num - 1];
			uint8_t duty_reg = pwm_duty[pwm_data.pwm_num - 1];
			
			if (pwm_data.mode == 1) {
				/* Restore automatic mode */
				int idx = pwm_data.pwm_num - 1;
				hwm_write(state, ctrl_reg, state->saved_pwm_ctrl[idx]);
				hwm_write(state, duty_reg, state->saved_pwm_duty[idx]);
				cmn_err(CE_NOTE, DRIVER_NAME ": PWM%d restored to automatic mode",
				    pwm_data.pwm_num);
			} else {
				/* Set manual mode (duty already set) */
				uint8_t duty = read_pwm_duty(state, duty_reg);
				uint8_t ctrl_val = duty & 0x7f;
				hwm_write(state, ctrl_reg, ctrl_val);
				cmn_err(CE_NOTE, DRIVER_NAME ": PWM%d set to manual mode",
				    pwm_data.pwm_num);
			}
		}
		mutex_exit(&state->mutex);
		break;
	
	case IT8613E_GET_INFO:
		info.chip_id = IT8613E_DEVID;
		info.num_fans = NUM_FANS;
		info.num_pwms = NUM_PWMS;
		info.num_temps = NUM_TEMPS;
		info.num_voltages = NUM_VOLTAGES;
		
		if (ddi_copyout(&info, (void *)arg, sizeof(info), mode))
			return (EFAULT);
		break;
	
	default:
		err = ENOTTY;
		break;
	}
	
	return (err);
}

static struct cb_ops it87_cb_ops = {
	it87_open,		/* open */
	it87_close,		/* close */
	nodev,			/* strategy */
	nodev,			/* print */
	nodev,			/* dump */
	nodev,			/* read */
	nodev,			/* write */
	it87_ioctl,		/* ioctl */
	nodev,			/* devmap */
	nodev,			/* mmap */
	nodev,			/* segmap */
	nochpoll,		/* poll */
	ddi_prop_op,		/* prop_op */
	NULL,			/* streamtab */
	D_NEW | D_MP,		/* flags */
	CB_REV,			/* cb_rev */
	nodev,			/* aread */
	nodev			/* awrite */
};

/*
 * Device operations
 */

static int
it87_attach(dev_info_t *dip, ddi_attach_cmd_t cmd)
{
	it87_state_t *state;
	int instance;
	uint16_t chip_id;
	uint8_t base_high, base_low;
	int hwm_base;
	char sensor_name[64];
	int i;
	
	if (cmd != DDI_ATTACH)
		return (DDI_FAILURE);
	
	instance = ddi_get_instance(dip);
	
	if (ddi_soft_state_zalloc(it87_state_head, instance) != DDI_SUCCESS)
		return (DDI_FAILURE);
	
	state = ddi_get_soft_state(it87_state_head, instance);
	state->dip = dip;
	mutex_init(&state->mutex, NULL, MUTEX_DRIVER, NULL);
	
	/* Initialize fault management */
	state->fm_caps = DDI_FM_ACCCHK_CAPABLE;
	ddi_fm_init(dip, &state->fm_caps, NULL);
	
	/* Detect IT8613E chip */
	superio_enter();
	chip_id = (superio_inb(DEVID) << 8) | superio_inb(DEVID + 1);
	
	if (chip_id != IT8613E_DEVID) {
		cmn_err(CE_WARN, DRIVER_NAME ": Expected IT8613E, found 0x%04x", chip_id);
		superio_exit();
		goto fail;
	}
	
	cmn_err(CE_NOTE, DRIVER_NAME ": IT8613E detected (chip_id=0x%04x)", chip_id);
	
	/* Enable and get base address */
	superio_select(PME);
	
	base_high = superio_inb(IT87_BASE_REG);
	base_low = superio_inb(IT87_BASE_REG + 1);
	hwm_base = (base_high << 8) | base_low;
	
	state->hwm_addr_reg = hwm_base + IT87_EC_OFFSET + IT87_ADDR_REG_OFFSET;
	state->hwm_data_reg = hwm_base + IT87_EC_OFFSET + IT87_DATA_REG_OFFSET;
	
	cmn_err(CE_NOTE, DRIVER_NAME ": HWM registers at 0x%04x/0x%04x",
	    state->hwm_addr_reg, state->hwm_data_reg);
	
	/* Save original PWM settings */
	for (i = 0; i < NUM_PWMS; i++) {
		state->saved_pwm_ctrl[i] = hwm_read(state, pwm_ctrl[i]);
		state->saved_pwm_duty[i] = hwm_read(state, pwm_duty[i]);
	}
	
	superio_exit();
	
	/* Create minor node for ioctl access */
	if (ddi_create_minor_node(dip, "it87", S_IFCHR, instance,
	    DDI_PSEUDO, 0) != DDI_SUCCESS) {
		cmn_err(CE_WARN, DRIVER_NAME ": Failed to create minor node");
		goto fail;
	}
	
	/* Register temperature sensors with ksensor */
	static const char *temp_names[] = { "HDDcage", "cpu" };
	for (i = 0; i < NUM_TEMPS; i++) {
		(void) snprintf(sensor_name, sizeof(sensor_name), "%s", temp_names[i]);
		if (ksensor_create(dip, &it87_temp_ops, (void *)(uintptr_t)i,
		    sensor_name, "ddi_sensor:temperature:motherboard", &state->temp_sensors[i]) != 0) {
			cmn_err(CE_WARN, DRIVER_NAME ": Failed to create temp sensor %d", i);
			goto fail;
		}
	}
	
	/* Register voltage sensors with ksensor */
	static const char *voltage_names[] = {
		"in0", "in1", "in2", "in3", "in4", "in5", "in6", "in7", "in8", "in9"
	};
	for (i = 0; i < NUM_VOLTAGES; i++) {
		(void) snprintf(sensor_name, sizeof(sensor_name), "%s", voltage_names[i]);
		if (ksensor_create(dip, &it87_voltage_ops, (void *)(uintptr_t)i,
		    sensor_name, "ddi_sensor:voltage:motherboard", &state->voltage_sensors[i]) != 0) {
			cmn_err(CE_WARN, DRIVER_NAME ": Failed to create voltage sensor %d", i);
			goto fail;
		}
	}
	
	state->attached = B_TRUE;
	ddi_report_dev(dip);
	
	cmn_err(CE_NOTE, DRIVER_NAME ": Driver attached successfully");
	return (DDI_SUCCESS);

fail:
	/* Clean up FM */
	if (state->fm_caps != 0) {
		ddi_fm_fini(dip);
	}
	
	mutex_destroy(&state->mutex);
	ddi_soft_state_free(it87_state_head, instance);
	return (DDI_FAILURE);
}

static int
it87_detach(dev_info_t *dip, ddi_detach_cmd_t cmd)
{
	it87_state_t *state;
	int instance, i;
	
	if (cmd != DDI_DETACH)
		return (DDI_FAILURE);
	
	instance = ddi_get_instance(dip);
	state = ddi_get_soft_state(it87_state_head, instance);
	
	if (state == NULL)
		return (DDI_FAILURE);
	
	/* Restore original PWM settings */
	for (i = 0; i < NUM_PWMS; i++) {
		hwm_write(state, pwm_ctrl[i], state->saved_pwm_ctrl[i]);
		hwm_write(state, pwm_duty[i], state->saved_pwm_duty[i]);
	}
	
	cmn_err(CE_NOTE, DRIVER_NAME ": PWM settings restored to BIOS defaults");
	
	/* Remove ksensor sensors */
	for (i = 0; i < NUM_TEMPS; i++) {
		if (state->temp_sensors[i] != 0)
			ksensor_remove(dip, state->temp_sensors[i]);
	}
	for (i = 0; i < NUM_VOLTAGES; i++) {
		if (state->voltage_sensors[i] != 0)
			ksensor_remove(dip, state->voltage_sensors[i]);
	}
	
	ddi_remove_minor_node(dip, NULL);
	
	/* Clean up FM */
	ddi_fm_fini(dip);
	
	mutex_destroy(&state->mutex);
	ddi_soft_state_free(it87_state_head, instance);
	
	cmn_err(CE_NOTE, DRIVER_NAME ": Driver detached");
	return (DDI_SUCCESS);
}

static int
it87_getinfo(dev_info_t *dip, ddi_info_cmd_t cmd, void *arg, void **resultp)
{
	it87_state_t *state;
	int instance = getminor((dev_t)arg);
	
	switch (cmd) {
	case DDI_INFO_DEVT2DEVINFO:
		state = ddi_get_soft_state(it87_state_head, instance);
		if (state == NULL)
			return (DDI_FAILURE);
		*resultp = state->dip;
		return (DDI_SUCCESS);
		
	case DDI_INFO_DEVT2INSTANCE:
		*resultp = (void *)(uintptr_t)instance;
		return (DDI_SUCCESS);
	}
	
	return (DDI_FAILURE);
}

static struct dev_ops it87_dev_ops = {
	DEVO_REV,
	0,
	it87_getinfo,
	nulldev,
	nulldev,
	it87_attach,
	it87_detach,
	nodev,
	&it87_cb_ops,
	NULL,
	NULL,
	ddi_quiesce_not_needed
};

static struct modldrv modldrv = {
	&mod_driverops,
	"ITE IT8613E Hardware Monitor v" DRIVER_VERSION,
	&it87_dev_ops
};

static struct modlinkage modlinkage = {
	MODREV_1,
	{ &modldrv, NULL }
};

int
_init(void)
{
	int ret;
	
	ret = ddi_soft_state_init(&it87_state_head, sizeof(it87_state_t), 1);
	if (ret != 0)
		return (ret);
	
	ret = mod_install(&modlinkage);
	if (ret != 0)
		ddi_soft_state_fini(&it87_state_head);
	
	return (ret);
}

int
_fini(void)
{
	int ret;
	
	ret = mod_remove(&modlinkage);
	if (ret == 0)
		ddi_soft_state_fini(&it87_state_head);
	
	return (ret);
}

int
_info(struct modinfo *modinfop)
{
	return (mod_info(&modlinkage, modinfop));
}
