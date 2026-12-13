#!/usr/bin/env perl
# SPDX-License-Identifier: GPL-3.0-or-later
# Package only enabled worker manifests; no Python in runtime or build paths.
use strict;
use warnings;
use JSON::PP ();
use File::Basename qw(dirname);
use File::Path qw(make_path);

@ARGV >= 2 or die "usage: select-workers.pl source.json destination.json [worker ...]\n";
my ($source, $destination, @chosen) = @ARGV;
my %selected = map { $_ => 1 } @chosen;
open my $input, '<', $source or die "open $source: $!\n";
local $/;
my $json = <$input>;
close $input;
my $document = JSON::PP->new->decode($json);
ref($document) eq 'HASH' && ref($document->{workers}) eq 'ARRAY'
    or die "invalid worker manifest\n";
my %available = map { $_->{engine} => 1 } @{$document->{workers}};
for my $worker (sort keys %selected) {
    $available{$worker} or die "unknown worker: $worker\n";
}
$document->{workers} =
    [ grep { $selected{$_->{engine}} } @{$document->{workers}} ];
make_path(dirname($destination));
open my $output, '>', $destination or die "write $destination: $!\n";
print {$output} JSON::PP->new->canonical->pretty->encode($document);
close $output or die "close $destination: $!\n";
