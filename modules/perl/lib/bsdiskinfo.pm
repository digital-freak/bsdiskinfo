package bsdiskinfo;

use 5.006;
use strict;
use warnings;

require Exporter;
our @ISA = qw(Exporter);

# Export core functions by default to match Lua behavior
our @EXPORT = qw(
    exists
    get_properties
    get_mounts
    get_smart_counters
);

our $VERSION = '0.1';

# Bootstrap and load the compiled C binary via XS interface component
require XSLoader;
XSLoader::load('bsdiskinfo', $VERSION);

1;
__END__

=head1 NAME

bsdiskinfo - Native Perl 5 XS bindings for FreeBSD bsdiskinfo library

=head1 SYNOPSIS

  use bsdiskinfo;

  if (exists("ada0")) {
      my $props = get_properties("ada0");
      print "Model: $props->{model}\n";
      print "Serial: $props->{serial}\n";
      
      my $mounts = get_mounts("ada0");
      for my $mnt (@$mounts) {
          print "Partition $mnt->{device} mounted at $mnt->{path}\n";
      }
  }

=head1 DESCRIPTION

This module provides high-performance Perl 5 wrappers over the native 
FreeBSD libbsdiskinfo engine. It maps low-level storage architecture C structs 
straight into fast Perl references (hashes and arrays).

=head1 METHODS

=over 4

=item B<exists($disk_name)>

Returns a boolean indicating if the target character device file node exists
under /dev/.

=item B<get_properties($disk_name)>

Returns a hash reference populated with device metadata (model, serial,
capacity, sector geometry) or undef on errors.

=item B<get_mounts($disk_name)>

Returns an array reference containing hash references of active partitions
mounted across filesystem layers.

=item B<get_smart_counters($disk_name)>

Returns an array reference storing unpacked vendor-specific S.M.A.R.T. memory
structures.

=back

=head1 LICENSE

This library is free software; you can redistribute it and/or modify
it under the terms of the BSD 2-Clause Simplified License.

=cut

