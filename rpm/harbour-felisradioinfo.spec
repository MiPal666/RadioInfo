Name:       harbour-felisradioinfo
Summary:    FelisRadioInfo network diagnostics
Version:    1.0.1
Release:    1
Group:      Qt/Qt
License:    GPL-3.0-or-later
URL:        https://github.com/MiPal666/RadioInfo
Source0:    %{name}-%{version}.tar.bz2

Requires:   sailfishsilica-qt5 >= 0.10.9
Requires:   iw
Requires:   iproute
Requires:   sailjail
Requires:   sailjail-permissions
# wpa_cli and systemd-resolve are optional diagnostic sources.
# Replace previous packages, including the unpublished 1.0.0-1 build.
Provides:   harbour-radioinfo = %{version}-%{release}
Obsoletes:  harbour-radioinfo <= %{version}-%{release}

BuildRequires:  pkgconfig(sailfishapp) >= 1.0.2
BuildRequires:  pkgconfig(Qt5Core)
BuildRequires:  pkgconfig(Qt5Qml)
BuildRequires:  pkgconfig(Qt5Quick)
BuildRequires:  pkgconfig(Qt5DBus)
BuildRequires:  pkgconfig(Qt5Network)
BuildRequires:  desktop-file-utils
BuildRequires:  qt5-qttools-linguist

%description
FelisRadioInfo cellular and Wi-Fi diagnostics for Sailfish OS.

%prep
%autosetup -n %{name}-%{version}

%build
%qmake5 RADIOINFO_BUILD_VERSION=%{version}-%{release}
%make_build

%install
%qmake5_install
install -D -m 0644 sailjail/FelisRadioInfoDiagnostics.permission %{buildroot}%{_sysconfdir}/sailjail/permissions/FelisRadioInfoDiagnostics.permission
install -d -m 0755 %{buildroot}%{_datadir}/%{name}/translations
lrelease -nounfinished translations/%{name}-cs.ts -qm %{buildroot}%{_datadir}/%{name}/translations/%{name}-cs.qm

desktop-file-install --delete-original \
    --dir %{buildroot}%{_datadir}/applications \
    %{buildroot}%{_datadir}/applications/*.desktop

%files
%license LICENSE
%doc README.md CHANGELOG.md
%{_bindir}/%{name}
%{_sysconfdir}/sailjail/permissions/FelisRadioInfoDiagnostics.permission
%{_datadir}/%{name}
%{_datadir}/applications/%{name}.desktop
%{_datadir}/icons/hicolor/*/apps/%{name}.png
