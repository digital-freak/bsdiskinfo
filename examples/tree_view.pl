#!/usr/bin/env perl

use strict;
use warnings;
use utf8;
use open qw/:std :encoding(utf8)/;

# Automatically inject local compilation paths for out-of-tree testing execution
use blib '../modules/perl';
use bsdiskinfo;

# Attempt to load standard FreeBSD sysctl bindings to read disks mapping arrays
my $disks_str = "";
if (eval { require BSD::Sysctl; 1 }) {
    $disks_str = BSD::Sysctl::sysctl("kern.disks") // "";
} else {
    # Fallback to pure shell execution path if BSD::Sysctl module is missing
    $disks_str = `sysctl -n kern.disks`;
    chomp($disks_str);
}

if (!$disks_str) {
    die "Error: Failed to query kern.disks operational tree components.\n";
}

# Parse disk names into a sorted sequential array structure
my @disks = sort (split /\s+/, $disks_str);

# In-memory dictionary map expanding basic S.M.A.R.T attribute metrics names
my %smart_names = (
    1   => "Raw_Read_Error_Rate",
    3   => "Spin_Up_Time",
    4   => "Start_Stop_Count",
    5   => "Reallocated_Sector_Ct",
    7   => "Seek_Error_Rate",
    9   => "Power_On_Hours",
    10  => "Spin_Retry_Count",
    12  => "Power_Cycle_Count",
    184 => "End-to-End_Error",
    187 => "Reported_Uncorrect",
    188 => "Command_Timeout",
    189 => "High_Fly_Writes",
    190 => "Airflow_Temperature_Cel",
    193 => "Load_Cycle_Count",
    194 => "Temperature_Celsius",
    195 => "Hardware_ECC_Recovered",
    197 => "Current_Pending_Sector",
    198 => "Offline_Uncorrectable",
    199 => "UDMA_CRC_Error_Count",
    240 => "Head_Flying_Hours",
    241 => "Total_LBAs_Written",
    242 => "Total_LBAs_Read"
);

print "=========================================================================\n";
print "  bsdiskinfo Nested Architecture Tree Map View Emulator (Perl 5 XS)\n";
print "=========================================================================\n\n";

# Traverse detected hardware storage entries loops
for my $disk (@disks) {
    next unless bsdiskinfo::exists($disk);
    
    my $props = get_properties($disk);
    next unless $props;

    # Format human readable capacities representation bounds
    my $size_str = "N/A";
    if ($props->{mediasize}) {
        my $gib = $props->{mediasize} / (1024 * 1024 * 1024);
        $size_str = $gib >= 1024 ? sprintf("%.1f TiB", $gib / 1024) : sprintf("%.1f GiB", $gib);
    }

    print "Drive node: /dev/$disk [$props->{type}, $size_str]\n";
    print "  ├─ Model    : $props->{model}\n";
    print "  ├─ Serial   : $props->{serial}\n";
    print "  ├─ Firmware : $props->{fw_version}\n";
    print "  └─ WWN      : $props->{wwn}\n";

    # Intercept and process partition mount hashes
    my $mounts = get_mounts($disk);
    if ($mounts && @$mounts) {
        print "  ├── Active Mounted Volumes:\n";
        for my $mnt (@$mounts) {
            print sprintf("  │    └─ /dev/%-7s -> %-20s (%s)\n", $mnt->{device}, $mnt->{path}, $mnt->{fstype});
        }
    } else {
        print "  ├── Active Mounted Volumes: None detected\n";
    }

    # Evaluate S.M.A.R.T diagnostic matrices data fields
    if ($props->{smart_supported}) {
        my $smart = get_smart_counters($disk);
        if ($smart && @$smart) {
            my $temp = "N/A";
            # Unpack temperature telemetry using low-byte bitmasking rules
            for my $attr (@$smart) {
                if ($attr->{id} == 194 || $attr->{id} == 190) {
                    $temp = sprintf("%d°C", $attr->{raw_val} & 0xFF);
                    last;
                }
            }
            print "  └── S.M.A.R.T. Operational Status: Enabled [Temp: $temp, Metrics: " . scalar(@$smart) . "]\n";
        } else {
            print "  └── S.M.A.R.T. Operational Status: Read Failed\n";
        }
    } else {
        print "  └── S.M.A.R.T. Operational Status: Not Supported\n";
    }
    print "-------------------------------------------------------------------------\n";
}

