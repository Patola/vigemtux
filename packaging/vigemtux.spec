# build.sh fills in the version.
Name:           vigemtux
Version:        @VERSION@
Release:        1
Summary:        ViGEmBus for games in Wine and Proton
License:        BSD-3-Clause
URL:            https://github.com/Patola/vigemtux
Source0:        %{url}/releases/download/v%{version}/%{name}-%{version}.tar.gz
BuildArch:      noarch
# The Windows programs in it are for Wine. Don't let rpm look for what they need.
AutoReqProv:    no
Requires:       python3 >= 3.9

# So that all distributions since 2021 can read it.
%global _binary_payload w19.zstdio

%description
Many Windows mods and tools make a virtual Xbox 360 or DualShock 4 controller
with the ViGEmBus driver. That driver can't run in Wine. vigemtux is one that
can, and looks the same to those programs. It is installed for one game at a
time, from Steam, Heroic, Lutris and others:

    vigemtux install NAME-OF-THE-GAME

%prep
%setup -q

%build

%install
sed -i '1s|.*|#!/usr/bin/python3|' vigemtux
install -d %{buildroot}%{_bindir} %{buildroot}%{_prefix}/lib/vigemtux
install -m755 vigemtux %{buildroot}%{_prefix}/lib/vigemtux
install -m644 launchers.py ViGEmBus.sys ViGEmBus.inf vigemtux-setup.exe %{buildroot}%{_prefix}/lib/vigemtux
ln -s ../lib/vigemtux/vigemtux %{buildroot}%{_bindir}/vigemtux

%files
%license LICENSE
%doc README.md
%{_bindir}/vigemtux
%{_prefix}/lib/vigemtux
