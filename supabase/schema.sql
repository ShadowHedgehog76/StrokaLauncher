-- Stroka Launcher : schéma Supabase
-- À exécuter une fois dans Supabase → SQL Editor → New query → Run.
-- Le script peut être relancé sans risque.

-- ---------------------------------------------------------------------------
-- Admins : les comptes autorisés à modifier les packs (via l'app admin)
-- ---------------------------------------------------------------------------
create table if not exists public.admins (
    user_id uuid primary key references auth.users (id) on delete cascade,
    created_at timestamptz not null default now()
);

create or replace function public.is_admin()
returns boolean
language sql
stable
security definer
set search_path = public
as $$
    select exists (select 1 from public.admins where user_id = auth.uid());
$$;

-- ---------------------------------------------------------------------------
-- Packs
-- ---------------------------------------------------------------------------
create table if not exists public.packs (
    id              uuid primary key default gen_random_uuid(),
    slug            text not null unique check (slug ~ '^[a-z0-9][a-z0-9-]{0,47}$'),
    name            text not null check (char_length(name) between 1 and 64),
    description     text not null default '',
    mc_version      text not null,
    loader          text not null check (loader in ('vanilla', 'fabric', 'forge', 'neoforge')),
    loader_version  text,
    server_address  text,
    logo_url        text,
    banner_url      text,
    published       boolean not null default false,
    allow_user_mods boolean not null default true,
    revision        integer not null default 1,
    sort_order      integer not null default 0,
    created_at      timestamptz not null default now(),
    updated_at      timestamptz not null default now(),
    check (loader = 'vanilla' or loader_version is not null)
);

-- Fichiers d'un pack (mods, configs…), installés dans le dossier du jeu du pack
create table if not exists public.pack_files (
    id       uuid primary key default gen_random_uuid(),
    pack_id  uuid not null references public.packs (id) on delete cascade,
    path     text not null check (
                 path ~ '^(mods|config|defaultconfigs|kubejs|resourcepacks|shaderpacks|essential)/'
                 and path !~ '(^|/)\.\.(/|$)'
                 and path !~ '\\'
             ),
    url      text not null,
    sha1     text not null check (sha1 ~ '^[0-9a-f]{40}$'),
    size     bigint not null check (size >= 0),
    kind     text not null default 'mod' check (kind in ('mod', 'config', 'other')),
    unique (pack_id, path)
);

-- Mods ajoutés par les joueurs (launcher) : autorisés ou non, pack par pack (bases créées avant cette option)
alter table public.packs add column if not exists allow_user_mods boolean not null default true;
-- Fond animé du pack (launcher et menus du jeu) : identifiant de thème, null = thème par défaut
alter table public.packs add column if not exists theme text;
-- Pack privé : visible seulement par les launchers qui envoient sa clé (en-tête x-stroka-keys), null = public
alter table public.packs add column if not exists access_key text;
-- Type : « minecraft » (pack Minecraft) ou « game » (jeu externe : fichiers par système, lancés tels quels)
alter table public.packs add column if not exists kind text not null default 'minecraft'
    check (kind in ('minecraft', 'game'));
-- Jeu externe : version affichée et fichier lancé par système
--   {"version": "1.0.2", "launch": {"windows": {"exec": "MonJeu.exe", "args": "--fullscreen"}, "macos": {…}, "linux": {…}}}
alter table public.packs add column if not exists game jsonb;
-- Gros fichier découpé en morceaux (limite de taille du stockage) : [{"url", "sha1", "size"}, …] dans l'ordre, null sinon
alter table public.pack_files add column if not exists parts jsonb;

create index if not exists pack_files_pack_id_idx on public.pack_files (pack_id);

-- Dossiers autorisés (mise à jour des bases créées avant l'ajout de « essential/ », config du mod Essential,
-- et des jeux externes : un dossier par système, « windows/ », « macos/ », « linux/ »)
alter table public.pack_files drop constraint if exists pack_files_path_check;
alter table public.pack_files add constraint pack_files_path_check check (
    path ~ '^(mods|config|defaultconfigs|kubejs|resourcepacks|shaderpacks|essential|windows|macos|linux)/'
    and path !~ '(^|/)\.\.(/|$)'
    and path !~ '\\'
);

create or replace function public.touch_updated_at()
returns trigger
language plpgsql
as $$
begin
    new.updated_at = now();
    return new;
end;
$$;

drop trigger if exists packs_touch on public.packs;
create trigger packs_touch before update on public.packs
    for each row execute function public.touch_updated_at();

-- ---------------------------------------------------------------------------
-- Sécurité (RLS) : lecture publique des packs publiés, écriture réservée aux admins
-- ---------------------------------------------------------------------------
alter table public.admins enable row level security;
alter table public.packs enable row level security;
alter table public.pack_files enable row level security;

drop policy if exists "admins: lire sa ligne" on public.admins;
create policy "admins: lire sa ligne" on public.admins
    for select to authenticated using (user_id = auth.uid());

-- Clés d'accès envoyées par le launcher : en-tête « x-stroka-keys: CLE1,CLE2 »
create or replace function public.request_access_keys()
returns text[]
language sql
stable
as $$
    select coalesce(
        string_to_array(nullif(current_setting('request.headers', true)::json ->> 'x-stroka-keys', ''), ','),
        '{}'::text[]
    );
$$;

-- Pack visible par la requête : publié et public, ou publié et privé avec sa clé (les admins voient tout)
create or replace function public.pack_visible(p_published boolean, p_access_key text)
returns boolean
language sql
stable
as $$
    select public.is_admin()
        or (p_published and (nullif(p_access_key, '') is null or p_access_key = any(public.request_access_keys())));
$$;

-- Fonctions du launcher qui fait la requête : en-tête « x-stroka-features: games,… »
create or replace function public.request_features()
returns text[]
language sql
stable
as $$
    select coalesce(
        string_to_array(nullif(current_setting('request.headers', true)::json ->> 'x-stroka-features', ''), ','),
        '{}'::text[]
    );
$$;

-- Comme pack_visible, et les jeux externes seulement pour les launchers qui savent les installer
-- (les versions plus anciennes du launcher les prendraient pour des packs Minecraft)
create or replace function public.pack_visible_kind(p_published boolean, p_access_key text, p_kind text)
returns boolean
language sql
stable
as $$
    select public.is_admin()
        or (public.pack_visible(p_published, p_access_key)
            and (coalesce(p_kind, 'minecraft') = 'minecraft' or 'games' = any(public.request_features())));
$$;

drop policy if exists "packs: lecture" on public.packs;
create policy "packs: lecture" on public.packs
    for select to anon, authenticated using (public.pack_visible_kind(published, access_key, kind));

drop policy if exists "packs: écriture admin" on public.packs;
create policy "packs: écriture admin" on public.packs
    for all to authenticated using (public.is_admin()) with check (public.is_admin());

drop policy if exists "fichiers: lecture" on public.pack_files;
create policy "fichiers: lecture" on public.pack_files
    for select to anon, authenticated using (
        exists (select 1 from public.packs p where p.id = pack_id and public.pack_visible_kind(p.published, p.access_key, p.kind))
    );

drop policy if exists "fichiers: écriture admin" on public.pack_files;
create policy "fichiers: écriture admin" on public.pack_files
    for all to authenticated using (public.is_admin()) with check (public.is_admin());

grant usage on schema public to anon, authenticated;
grant select on public.packs, public.pack_files to anon, authenticated;
grant insert, update, delete on public.packs, public.pack_files to authenticated;
grant select on public.admins to authenticated;
grant execute on function public.is_admin() to anon, authenticated;
grant execute on function public.request_access_keys() to anon, authenticated;
grant execute on function public.pack_visible(boolean, text) to anon, authenticated;
grant execute on function public.request_features() to anon, authenticated;
grant execute on function public.pack_visible_kind(boolean, text, text) to anon, authenticated;

-- ---------------------------------------------------------------------------
-- Stockage : bucket public « packs » (lecture libre, envoi réservé aux admins)
-- Les fichiers sont rangés par empreinte SHA1 : un même mod n'est stocké qu'une fois.
-- ---------------------------------------------------------------------------
insert into storage.buckets (id, name, public)
values ('packs', 'packs', true)
on conflict (id) do update set public = true;

drop policy if exists "packs: admins lisent" on storage.objects;
create policy "packs: admins lisent" on storage.objects
    for select to authenticated using (bucket_id = 'packs' and public.is_admin());

drop policy if exists "packs: admins envoient" on storage.objects;
create policy "packs: admins envoient" on storage.objects
    for insert to authenticated with check (bucket_id = 'packs' and public.is_admin());

drop policy if exists "packs: admins modifient" on storage.objects;
create policy "packs: admins modifient" on storage.objects
    for update to authenticated using (bucket_id = 'packs' and public.is_admin());

drop policy if exists "packs: admins suppriment" on storage.objects;
create policy "packs: admins suppriment" on storage.objects
    for delete to authenticated using (bucket_id = 'packs' and public.is_admin());

-- ---------------------------------------------------------------------------
-- Fonds animés créés dans l'éditeur de l'admin (un pack les utilise avec le thème « scene:<id> »)
-- ---------------------------------------------------------------------------
create table if not exists public.scenes (
    id         uuid primary key default gen_random_uuid(),
    name       text not null check (char_length(name) between 1 and 64),
    data       jsonb not null,
    created_at timestamptz not null default now(),
    updated_at timestamptz not null default now()
);

drop trigger if exists scenes_touch on public.scenes;
create trigger scenes_touch before update on public.scenes
    for each row execute function public.touch_updated_at();

alter table public.scenes enable row level security;

drop policy if exists "scenes: lecture" on public.scenes;
create policy "scenes: lecture" on public.scenes for select to anon, authenticated using (true);

drop policy if exists "scenes: écriture admin" on public.scenes;
create policy "scenes: écriture admin" on public.scenes
    for all to authenticated using (public.is_admin()) with check (public.is_admin());

grant select on public.scenes to anon, authenticated;
grant insert, update, delete on public.scenes to authenticated;

-- ---------------------------------------------------------------------------
-- Remplacement atomique de la liste des fichiers d'un pack (utilisé par l'app admin)
-- ---------------------------------------------------------------------------
create or replace function public.replace_pack_files(p_pack_id uuid, p_files jsonb)
returns integer
language plpgsql
security invoker
set search_path = public
as $$
declare
    new_revision integer;
begin
    if not public.is_admin() then
        raise exception 'réservé aux admins';
    end if;
    delete from public.pack_files where pack_id = p_pack_id;
    insert into public.pack_files (pack_id, path, url, sha1, size, kind, parts)
    select p_pack_id, f ->> 'path', f ->> 'url', f ->> 'sha1', (f ->> 'size')::bigint, coalesce(f ->> 'kind', 'mod'),
           case when jsonb_typeof(f -> 'parts') = 'array' then f -> 'parts' end
    from jsonb_array_elements(p_files) as f;
    update public.packs set revision = revision + 1 where id = p_pack_id returning revision into new_revision;
    return new_revision;
end;
$$;

grant execute on function public.replace_pack_files(uuid, jsonb) to authenticated;
