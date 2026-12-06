Name:           zsv
Version:        1.4.4
Release:        1%{?dist}
Summary:        Tabular data Swiss-army knife CLI

License:        MIT
URL:            https://github.com/liquidaty/zsv
Source0:        %{url}/archive/v%{version}/%{name}-%{version}.tar.gz
Source1:        zsv.1

BuildRequires:  gcc
BuildRequires:  make
BuildRequires:  ncurses-devel

ExcludeArch:    ppc64le

%description
zsv is a fast and extensible CLI utility for CSV data.
It achieves high performance using SIMD operations,
efficient memory use and other optimization techniques,
and can also parse generic-delimited and fixed-width
formats, as well as multi-row-span headers.

%package devel
Summary:        C headers and development files for %{name}
Requires:       %{name}%{?_isa} = %{version}-%{release}

%description devel
The %{name}-devel package contains the C headers and unversioned
shared library symlink needed to develop applications using %{name}.

%prep
%autosetup

%build
export CFLAGS="%{optflags}"
export LDFLAGS="%{build_ldflags}"
./configure \
    --exec-prefix=$PWD/build/usr \
    --libdir=$PWD/build/usr/%{_libdir} \
    --enable-shared \
    --ncurses-dynamic \
    --arch=none \
%ifarch %{ix86}
    --force-sse2=no \
%endif
make build VERSION=%{version}

%install
make install VERSION=%{version}

# Create build root tree
mkdir -p %{buildroot}%{_bindir}
mkdir -p %{buildroot}%{_includedir}/zsv
mkdir -p %{buildroot}%{_libdir}
mkdir -p %{buildroot}%{_mandir}/man1

# Install binary
install -p -m 755 build/usr/bin/zsv %{buildroot}%{_bindir}/

# Install headers
install -p -m 644 build/usr/include/zsv.h %{buildroot}%{_includedir}/
cp -pr build/usr/include/zsv/* %{buildroot}%{_includedir}/zsv/

# Install shared library and preserve symlinks
cp -a build/usr/%{_libdir}/libzsv.so* %{buildroot}%{_libdir}/

# Install manpage (rpmbuild handles compression automatically)
install -p -m 644 %{SOURCE1} %{buildroot}%{_mandir}/man1/zsv.1

%check

%files
%{_bindir}/zsv
%{_libdir}/libzsv.so.*
%{_mandir}/man1/zsv.1*
%doc README.md
%license LICENSE

%files devel
%{_includedir}/zsv.h
%dir %{_includedir}/zsv
%{_includedir}/zsv/*
%{_libdir}/libzsv.so

%changelog
* Tue Dec 01 2026 Azeem Sajid <azeem.sajid@gmail.com> - 1.4.4-1
- Initial version of the package
