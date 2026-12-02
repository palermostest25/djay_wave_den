#!/usr/bin/perl
# Listen for OSC on one UDP port and write every message as one JSON line: perl only, as macOS ships it (no Python,
# no Xcode). Usage: perl osc_listen.pl OUT.jsonl SECONDS [PORT]   (port 9000 by default)
use strict;
use warnings;
use IO::Socket::INET;
use IO::Select;
use Time::HiRes qw(time);

my ($out, $seconds, $port) = (@ARGV, 9000)[0, 1, 2];
die "usage: perl osc_listen.pl OUT.jsonl SECONDS [PORT]\n" unless defined $out && defined $seconds;
my $sock = IO::Socket::INET->new(LocalPort => $port, Proto => 'udp', ReuseAddr => 1) or die "port $port: $!\n";
my $sel = IO::Select->new($sock);
open(my $fh, '>', $out) or die "$out: $!\n";
$fh->autoflush(1);
print "listening on $port\n";

sub str {    # OSC string at $i: (text, next offset)
    my ($d, $i) = @_;
    my $end = index($d, "\0", $i);
    $end = length($d) if $end < 0;
    return (substr($d, $i, $end - $i), ($end + 4) & ~3);
}
sub esc { my $s = shift; $s =~ s/(["\\])/\\$1/g; $s =~ s/([\x00-\x1f])/sprintf('\\u%04x', ord $1)/ge; "\"$s\"" }
sub num { my $v = shift; return 'null' if $v != $v; my $s = sprintf('%.9g', $v); $s =~ /^-?[\d.e+-]+$/i ? $s : 'null' }

sub message {
    my $d = shift;
    my ($addr, $i) = str($d, 0);
    return '{"address":' . esc($addr) . ',"args":[]}' if $i >= length($d) || substr($d, $i, 1) ne ',';
    my $tags;
    ($tags, $i) = str($d, $i);
    my @args;
    for my $t (split //, substr($tags, 1)) {
        if    ($t eq 'i') { push @args, unpack('l>', substr($d, $i, 4)); $i += 4 }
        elsif ($t eq 'f') { push @args, num(unpack('f>', substr($d, $i, 4))); $i += 4 }
        elsif ($t eq 'h') { push @args, unpack('q>', substr($d, $i, 8)); $i += 8 }
        elsif ($t eq 'd') { push @args, num(unpack('d>', substr($d, $i, 8))); $i += 8 }
        elsif ($t eq 't') { push @args, '{"timetag":' . unpack('Q>', substr($d, $i, 8)) . '}'; $i += 8 }
        elsif ($t eq 's' || $t eq 'S') { my $s; ($s, $i) = str($d, $i); push @args, esc($s) }
        elsif ($t eq 'b') { my $n = unpack('l>', substr($d, $i, 4)); $i += 4;
                            push @args, '{"blob":"' . unpack('H*', substr($d, $i, $n)) . '"}'; $i += ($n + 3) & ~3 }
        elsif ($t eq 'T') { push @args, 'true' }
        elsif ($t eq 'F') { push @args, 'false' }
        elsif ($t eq 'N') { push @args, 'null' }
        else              { push @args, esc("?$t") }
    }
    return '{"address":' . esc($addr) . ',"types":' . esc($tags) . ',"args":[' . join(',', @args) . ']}';
}

sub decode {
    my $d = shift;
    return (message($d)) unless substr($d, 0, 8) eq "#bundle\0";
    my @m;
    my $i = 16;
    while ($i + 4 <= length($d)) {
        my $n = unpack('l>', substr($d, $i, 4));
        push @m, decode(substr($d, $i + 4, $n));
        $i += 4 + $n;
    }
    return @m;
}

my $end = time + $seconds;
my $count = 0;
while (time < $end) {
    next unless $sel->can_read(0.5);
    my $from = $sock->recv(my $data, 65535);
    my $msgs = eval { join(',', decode($data)) };
    my $rec = sprintf('{"t":%.4f,"bytes":%d,', time, length $data);
    $rec .= defined $msgs ? "\"messages\":[$msgs]}" : '"raw":"' . unpack('H*', $data) . '"}';
    print $fh "$rec\n";
    $count++;
}
print "$count packets\n";
