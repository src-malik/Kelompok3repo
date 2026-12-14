create table public.readings (
  id bigint generated always as identity primary key,
  created_at timestamptz not null default now(),
  seq bigint,
  jarak_air_cm real not null,
  tinggi_air_cm real not null,
  status text not null check (status in ('AMAN','WASPADA','BAHAYA')),
  rssi integer,
  snr real
);
create index readings_created_at_idx on public.readings (created_at desc);

-- Hanya backend (secret key) yang boleh mengakses tabel
alter table public.readings enable row level security;
revoke all on public.readings from anon, authenticated;
grant select, insert on public.readings to service_role;
