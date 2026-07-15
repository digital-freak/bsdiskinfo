/*
 * smart.h - Shared ATA S.M.A.R.T. structures and attribute definitions
 * for diskinfo module and smartdump utility.
 *
 * Supports cross-vendor parsing for HDD (including Helium drives), 
 * SATA SSD, and Enterprise storage controllers.
 */

#ifndef _DISKINFO_SMART_H_
#define _DISKINFO_SMART_H_

#include <stdint.h>

#pragma pack(push, 1)
/* 12-byte layout of an individual ATA S.M.A.R.T. attribute */
struct smart_attribute {
    uint8_t  id;          /* Attribute ID */
    uint16_t status;      /* Status flags */
    uint8_t  current;     /* Normalized Value */
    uint8_t  worst;       /* Worst Value */
    uint8_t  raw[6];      /* 48-bit Raw Value register matrix */
    uint8_t  reserv;
};

/* 512-byte payload sector returned by SMART READ DATA (0xD0) */
struct smart_values {
    uint16_t rev;         /* Structure revision */
    struct smart_attribute attr[30]; /* 30 sequential attributes */
    uint8_t  reserved[149];/* Vendor specific padding bytes */
    uint8_t  chksum;      /* Data integrity checksum */
};
#pragma pack(pop)

/* 
 * Universal and safe cross-vendor temperature parsing rule.
 * Grabs the first raw byte for Seagate's noisy multi-byte registers
 * and reads the full 48-bit value for Toshiba/WD/Samsung/Intel,
 * safely filtering out vendor-specific debug telemetry.
 */
static inline int parse_smart_temperature(struct smart_attribute *a) {
    uint64_t raw_val = 0;
    for (int b = 0; b < 6; b++) {
        raw_val |= ((uint64_t)a->raw[b]) << (b * 8);
    }
    
    /* If the full 48-bit value is reasonable, return it directly */
    if (raw_val > 0 && raw_val < 150) {
        return (int)raw_val;
    }
    /* Fallback for Seagate: current real temperature is always in the first byte */
    return (int)a->raw[0];
}

/*
 * Decodes Seagate's packed 48-bit temperature telemetry for Attribute 190.
 * Format: [Byte 3: Max] [Byte 2: Min] [Byte 1: Debug] [Byte 0: Current]
 */
static inline void decode_seagate_attr190(uint64_t raw_val, int *cur, int *min, int *max) {
    *cur = (int)(raw_val & 0xFF);
    *min = (int)((raw_val >> 16) & 0xFF);
    *max = (int)((raw_val >> 24) & 0xFF);
}

/*
 * Decodes Seagate's packed 48-bit temperature telemetry for Attribute 194.
 * Format: [Byte 5: Min lifetime] ... [Byte 0: Current]
 */
static inline void decode_seagate_attr194(uint64_t raw_val, int *cur, int *min) {
    *cur = (int)(raw_val & 0xFF);
    *min = (int)((raw_val >> 40) & 0xFF);
}

/* 
 * Universal ATA/ATAPI SMART Attribute dictionary compliant with T13 standard.
 * Declared as static inline to safely include across multiple compilation units.
 */
static inline const char *get_attr_name(uint8_t id) {
    switch (id) {
        case 1:   return "Raw_Read_Error_Rate";
        case 2:   return "Throughput_Performance";
        case 3:   return "Spin_Up_Time";
        case 4:   return "Start_Stop_Count";
        case 5:   return "Reallocated_Sector_Ct";
        case 7:   return "Seek_Error_Rate";
        case 8:   return "Seek_Time_Performance";
        case 9:   return "Power_On_Hours";
        case 10:  return "Spin_Retry_Count";
        case 12:  return "Power_Cycle_Count";
        case 16:  return "Helium_Level_WD";
        case 22:  return "Current_Helium_Level";    /* HGST / Hitachi Helium Drives */
        case 168: return "SATA_Phy_Error_Count";
        case 169: return "Remaining_Lifetime_SSD";  /* Kingston / Phison Controllers */
        case 170: return "Bad_Block_Count_SSD";
        case 171: return "Program_Fail_Count_SSD";
        case 172: return "Erase_Fail_Count_SSD";
        case 173: return "Wear_Leveling_Count";     /* Universal SSD Wear Counter */
        case 174: return "Unexpected_Power_Loss";
        case 175: return "Power_Loss_Protect_Fail"; /* Intel SSD Capacitor Monitor */
        case 176: return "Erase_Pool_Block_Count";
        case 177: return "Wear_Range_Delta";
        case 179: return "Used_Rsvd_Blk_Cnt_Tot";
        case 180: return "Unused_Reserved_Blk_Cnt";
        case 181: return "Program_Fail_Count_SSD";
        case 182: return "Erase_Fail_Count_SSD";
        case 183: return "SATA_Downshift_Error_Ct";
        case 184: return "End-to-End_Error";
        case 187: return "Reported_Uncorrect";
        case 188: return "Command_Timeout";
        case 189: return "High_Fly_Writes";
        case 190: return "Airflow_Temperature_Cel";
        case 192: return "Power-Off_Retract_Count";
        case 193: return "Load_Cycle_Count";
        case 194: return "Temperature_Celsius";
        case 195: return "Hardware_ECC_Recovered";
        case 196: return "Reallocation_Event_Ct";
        case 197: return "Current_Pending_Sector";  /* Crucial HDD Health Marker */
        case 198: return "Offline_Uncorrectable";
        case 199: return "UDMA_CRC_Error_Count";    /* Interface/Cable Error Counter */
        case 200: return "Write_Error_Rate";        /* WD / Multi-vendor HDD Health */
        case 201: return "Soft_Read_Error_Rate";
        case 202: return "Percentage_Used_Life";    /* SSD Remaining Life % */
        case 218: return "SATA_CRC_Error_Count";
        case 231: return "SSD_Life_Left";
        case 232: return "Available_Reserv_Space";   /* SSD Available Reserved Flash % */
        case 233: return "Media_Wearout_Indicator";
        case 234: return "NAND_Writes_GiB";         /* Silicon Motion / SandForce SSD */
        case 235: return "POR_Recovery_Count";       /* Samsung SSD Panic Recovery Count */
        case 240: return "Head_Flying_Hours";
        case 241: return "Total_LBAs_Written";       /* NAND TBW Metric */
        case 242: return "Total_LBAs_Read";          /* Host Reads Metric */
        case 243: return "Total_LBAs_Written_Exp";   /* Expanded Write Counter */
        case 244: return "Thermal_Throttle_Count";   /* SSD Overheating Throttling Events */
        default:  return "Vendor_Specific";
    }
}

#endif /* _DISKINFO_SMART_H_ */

