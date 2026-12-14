# OTA confinement

The root OTA controller starts two children. Before either handles a network
request, each enters its own mount namespace and chroot, replaces the
launcher's supplementary groups, drops to its role's numeric IDs and
clears its capabilities. Each enables no-new-privileges and installs its
seccomp filters. Failure at any of these steps stops the child's operation.

| Role | Real, effective and saved UID/GID | Exact supplementary groups | Role-specific read-only input |
| --- | --- | --- | --- |
| Connector | 65531 / 65531 | 3003 (`AID_INET`) only | `/etc/resolv.conf` |
| Download worker | 65532 / 65532 | Empty | `/usr/share/tortos/card/Brickby/cacert.pem` |

On the Brick kernel, `CONFIG_ANDROID_PARANOID_NETWORK` requires
`AID_INET` for unprivileged Internet socket creation. The controller's
connector child sets this one supplementary GID before dropping its
primary GID and UID. Membership lasts for that process. Both roles finish
with empty effective, permitted, inheritable, bounding and ambient
capability sets.

Both jails also bind `/lib` and `/usr/lib` read-only. In the private
tmpfs, the root child explicitly sets each newly created parent directory
to mode `0755` so the dropped identity can traverse it even under umask
`077`. Existing directories retain their modes. Each bind preserves the
source inode's ownership and permissions and uses `ro,nodev,nosuid`.

## Threat model

The worker handles HTTPS responses and release metadata. In the default
development build, the controller passes a read-only credential pipe to
the worker. The worker validates the temporary fine-grained PAT and sends
it only to the pinned GitHub API. The public build discards caller stdin
before allocating internal descriptors and uses anonymous access to that API.
Both builds require the pinned repository ID and name and enforce their
configured visibility. The CDN receives no API Authorization header.
The connector accepts only a fixed API or CDN host ID from the worker
over their inherited channel. The worker's filter denies socket creation,
connection retargeting and destination-bearing sends. It can send arbitrary
bytes on a validated connection it receives. The native installer retains
authority over signature verification, inactive-slot writes and trial
staging.

The connector is trusted to enforce destination policy. It receives only
its IPC descriptor. Seccomp permits it to create IPv4, IPv6 and netlink
sockets. It uses the configured resolver, checks addresses and routes,
and passes a connected TCP descriptor for an approved public, nonlocal
peer on port 443. GID 3003 authorizes Internet socket creation at the
kernel level. The hostname, address and port restrictions depend on the
connector remaining trustworthy. Its jail excludes credentials, the CA
file, shared storage, state and the installer.

## Delivery storage and memory

The controller opens a dedicated 96 MiB tmpfs at
`/run/brickby-ota/staging` for installation only. It mounts lazily after
native installer preflight has passed in PID 1's mount namespace. The
controller keeps that namespace. Only the worker and connector enter
private confinement. The controller requires a root:root 0700 directory
on a distinct writable tmpfs with nodev, nosuid and noexec. It checks
filesystem size, the exact mountpoint, parent mount ID, source label and
filesystem root. Before the descriptor handoff it reopens the staging
directory and checks that it still denotes the same mount and inode.
Unavailable or unsuitable staging stops delivery. There is no persistent
download path and no change to files left by a previous firmware on p5.

The worker receives only the existing writable partial descriptor, not
the staging directory. The controller reopens the complete file
read-only, verifies its size and digest against the delivery result,
and unlinks the owned name before passing the descriptor. The native
installer still makes a separate sealed snapshot, authenticates it and
enforces its existing namespace, shutdown and transaction requirements.

The controller requires zero swap and a 128 MiB reserve in
`/proc/meminfo`. Before metadata it admits two 96 MiB copies plus that
reserve (320 MiB). During delivery the same controller wait samples
memory approximately every 125 ms. With validated size, the budget
includes remaining staging bytes and a full page-rounded snapshot.
Only the observed allocated pages of the partial are credited as
already charged against MemAvailable. It stops and reaps delivery on
insufficient memory. The last check, after digest verification and
unlink, requires the reserve plus one snapshot while the source
descriptor still holds the first copy. Missing or unusable memory data
also rejects delivery. This is sampled admission, not a kernel memory
reservation. The native installer's separate existing admission check
and authentication remain authoritative after handoff.

An install refused by the controller's memory policy exits 16 and emits
`BBOTA1\terror\tinsufficient-memory` before handoff. Storage and explicit
user cancellation retain their own results. The controller removes its
owned partial on checked failure paths and leaves the empty mount
available for later installs. A process killed before cleanup can leave
only a RAM-backed partial, which the next install checks and replaces.
