-- Stroka Launcher : schéma de la base (Supabase auto-hébergé, database.stroka.cloud)
-- À exécuter dans Studio → SQL Editor → New query → Run. Le script peut être relancé sans risque.
--
-- La base est partagée avec d'autres projets : tout ce qui est au launcher commence par « strokalauncher_ »
-- (tables, fonctions, index, règles, bucket), et rien d'autre n'est modifié. Les comptes (auth.users) sont
-- communs à tous les projets ; le serveur n'envoie aucun e-mail et les confirme d'office.

-- ---------------------------------------------------------------------------
-- Admins : les comptes autorisés à modifier les packs (via l'app admin)
-- ---------------------------------------------------------------------------
create table if not exists public.strokalauncher_admins (
    user_id uuid primary key references auth.users (id) on delete cascade,
    created_at timestamptz not null default now()
);

create or replace function public.strokalauncher_is_admin()
returns boolean
language sql
stable
security definer
set search_path = public
as $$
    select exists (select 1 from public.strokalauncher_admins where user_id = auth.uid());
$$;

-- ---------------------------------------------------------------------------
-- Packs
-- ---------------------------------------------------------------------------
create table if not exists public.strokalauncher_packs (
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
create table if not exists public.strokalauncher_pack_files (
    id       uuid primary key default gen_random_uuid(),
    pack_id  uuid not null references public.strokalauncher_packs (id) on delete cascade,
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
alter table public.strokalauncher_packs add column if not exists allow_user_mods boolean not null default true;
-- Fond animé du pack (launcher et menus du jeu) : identifiant de thème, null = thème par défaut
alter table public.strokalauncher_packs add column if not exists theme text;
-- Pack privé : visible seulement par les launchers qui envoient sa clé (en-tête x-stroka-keys), null = public
alter table public.strokalauncher_packs add column if not exists access_key text;
-- Type : « minecraft » (pack Minecraft) ou « game » (jeu externe : fichiers par système, lancés tels quels)
alter table public.strokalauncher_packs add column if not exists kind text not null default 'minecraft'
    check (kind in ('minecraft', 'game'));
-- Jeu externe : version affichée et fichier lancé par système
--   {"version": "1.0.2", "launch": {"windows": {"exec": "MonJeu.exe", "args": "--fullscreen"}, "macos": {…}, "linux": {…}}}
alter table public.strokalauncher_packs add column if not exists game jsonb;
-- Gros fichier découpé en morceaux (limite de taille du stockage) : [{"url", "sha1", "size"}, …] dans l'ordre, null sinon
alter table public.strokalauncher_pack_files add column if not exists parts jsonb;

create index if not exists strokalauncher_pack_files_pack_id_idx on public.strokalauncher_pack_files (pack_id);

-- Dossiers autorisés (mise à jour des bases créées avant l'ajout de « essential/ », config du mod Essential,
-- et des jeux externes : un dossier par système, « windows/ », « macos/ », « linux/ »)
alter table public.strokalauncher_pack_files drop constraint if exists strokalauncher_pack_files_path_check;
alter table public.strokalauncher_pack_files add constraint strokalauncher_pack_files_path_check check (
    path ~ '^(mods|config|defaultconfigs|kubejs|resourcepacks|shaderpacks|essential|windows|macos|linux)/'
    and path !~ '(^|/)\.\.(/|$)'
    and path !~ '\\'
);

create or replace function public.strokalauncher_touch_updated_at()
returns trigger
language plpgsql
as $$
begin
    new.updated_at = now();
    return new;
end;
$$;

drop trigger if exists strokalauncher_packs_touch on public.strokalauncher_packs;
create trigger strokalauncher_packs_touch before update on public.strokalauncher_packs
    for each row execute function public.strokalauncher_touch_updated_at();

-- ---------------------------------------------------------------------------
-- Sécurité (RLS) : lecture publique des packs publiés, écriture réservée aux admins
-- ---------------------------------------------------------------------------
alter table public.strokalauncher_admins enable row level security;
alter table public.strokalauncher_packs enable row level security;
alter table public.strokalauncher_pack_files enable row level security;

drop policy if exists "strokalauncher admins: lire sa ligne" on public.strokalauncher_admins;
create policy "strokalauncher admins: lire sa ligne" on public.strokalauncher_admins
    for select to authenticated using (user_id = auth.uid());

-- Clés d'accès envoyées par le launcher : en-tête « x-stroka-keys: CLE1,CLE2 »
create or replace function public.strokalauncher_request_access_keys()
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
create or replace function public.strokalauncher_pack_visible(p_published boolean, p_access_key text)
returns boolean
language sql
stable
as $$
    select public.strokalauncher_is_admin()
        or (p_published and (nullif(p_access_key, '') is null or p_access_key = any(public.strokalauncher_request_access_keys())));
$$;

-- Fonctions du launcher qui fait la requête : en-tête « x-stroka-features: games,… »
create or replace function public.strokalauncher_request_features()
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
create or replace function public.strokalauncher_pack_visible_kind(p_published boolean, p_access_key text, p_kind text)
returns boolean
language sql
stable
as $$
    select public.strokalauncher_is_admin()
        or (public.strokalauncher_pack_visible(p_published, p_access_key)
            and (coalesce(p_kind, 'minecraft') = 'minecraft' or 'games' = any(public.strokalauncher_request_features())));
$$;

drop policy if exists "strokalauncher packs: lecture" on public.strokalauncher_packs;
create policy "strokalauncher packs: lecture" on public.strokalauncher_packs
    for select to anon, authenticated using (public.strokalauncher_pack_visible_kind(published, access_key, kind));

drop policy if exists "strokalauncher packs: écriture admin" on public.strokalauncher_packs;
create policy "strokalauncher packs: écriture admin" on public.strokalauncher_packs
    for all to authenticated using (public.strokalauncher_is_admin()) with check (public.strokalauncher_is_admin());

drop policy if exists "strokalauncher fichiers: lecture" on public.strokalauncher_pack_files;
create policy "strokalauncher fichiers: lecture" on public.strokalauncher_pack_files
    for select to anon, authenticated using (
        exists (select 1 from public.strokalauncher_packs p where p.id = pack_id and public.strokalauncher_pack_visible_kind(p.published, p.access_key, p.kind))
    );

drop policy if exists "strokalauncher fichiers: écriture admin" on public.strokalauncher_pack_files;
create policy "strokalauncher fichiers: écriture admin" on public.strokalauncher_pack_files
    for all to authenticated using (public.strokalauncher_is_admin()) with check (public.strokalauncher_is_admin());

grant usage on schema public to anon, authenticated;
grant select on public.strokalauncher_packs, public.strokalauncher_pack_files to anon, authenticated;
grant insert, update, delete on public.strokalauncher_packs, public.strokalauncher_pack_files to authenticated;
grant select on public.strokalauncher_admins to authenticated;
grant execute on function public.strokalauncher_is_admin() to anon, authenticated;
grant execute on function public.strokalauncher_request_access_keys() to anon, authenticated;
grant execute on function public.strokalauncher_pack_visible(boolean, text) to anon, authenticated;
grant execute on function public.strokalauncher_request_features() to anon, authenticated;
grant execute on function public.strokalauncher_pack_visible_kind(boolean, text, text) to anon, authenticated;

-- ---------------------------------------------------------------------------
-- Stockage : bucket public « packs » (lecture libre, envoi réservé aux admins)
-- Les fichiers sont rangés par empreinte SHA1 : un même mod n'est stocké qu'une fois.
-- ---------------------------------------------------------------------------
insert into storage.buckets (id, name, public)
values ('strokalauncher_packs', 'strokalauncher_packs', true)
on conflict (id) do update set public = true;

drop policy if exists "strokalauncher packs: admins lisent" on storage.objects;
create policy "strokalauncher packs: admins lisent" on storage.objects
    for select to authenticated using (bucket_id = 'strokalauncher_packs' and public.strokalauncher_is_admin());

drop policy if exists "strokalauncher packs: admins envoient" on storage.objects;
create policy "strokalauncher packs: admins envoient" on storage.objects
    for insert to authenticated with check (bucket_id = 'strokalauncher_packs' and public.strokalauncher_is_admin());

drop policy if exists "strokalauncher packs: admins modifient" on storage.objects;
create policy "strokalauncher packs: admins modifient" on storage.objects
    for update to authenticated using (bucket_id = 'strokalauncher_packs' and public.strokalauncher_is_admin());

drop policy if exists "strokalauncher packs: admins suppriment" on storage.objects;
create policy "strokalauncher packs: admins suppriment" on storage.objects
    for delete to authenticated using (bucket_id = 'strokalauncher_packs' and public.strokalauncher_is_admin());

-- ---------------------------------------------------------------------------
-- Fonds animés créés dans l'éditeur de l'admin (un pack les utilise avec le thème « scene:<id> »)
-- ---------------------------------------------------------------------------
create table if not exists public.strokalauncher_scenes (
    id         uuid primary key default gen_random_uuid(),
    name       text not null check (char_length(name) between 1 and 64),
    data       jsonb not null,
    created_at timestamptz not null default now(),
    updated_at timestamptz not null default now()
);

drop trigger if exists strokalauncher_scenes_touch on public.strokalauncher_scenes;
create trigger strokalauncher_scenes_touch before update on public.strokalauncher_scenes
    for each row execute function public.strokalauncher_touch_updated_at();

alter table public.strokalauncher_scenes enable row level security;

drop policy if exists "strokalauncher scenes: lecture" on public.strokalauncher_scenes;
create policy "strokalauncher scenes: lecture" on public.strokalauncher_scenes for select to anon, authenticated using (true);

drop policy if exists "strokalauncher scenes: écriture admin" on public.strokalauncher_scenes;
create policy "strokalauncher scenes: écriture admin" on public.strokalauncher_scenes
    for all to authenticated using (public.strokalauncher_is_admin()) with check (public.strokalauncher_is_admin());

grant select on public.strokalauncher_scenes to anon, authenticated;
grant insert, update, delete on public.strokalauncher_scenes to authenticated;

-- ---------------------------------------------------------------------------
-- Remplacement atomique de la liste des fichiers d'un pack (utilisé par l'app admin)
-- ---------------------------------------------------------------------------
create or replace function public.strokalauncher_replace_pack_files(p_pack_id uuid, p_files jsonb)
returns integer
language plpgsql
security invoker
set search_path = public
as $$
declare
    new_revision integer;
begin
    if not public.strokalauncher_is_admin() then
        raise exception 'réservé aux admins';
    end if;
    delete from public.strokalauncher_pack_files where pack_id = p_pack_id;
    insert into public.strokalauncher_pack_files (pack_id, path, url, sha1, size, kind, parts)
    select p_pack_id, f ->> 'path', f ->> 'url', f ->> 'sha1', (f ->> 'size')::bigint, coalesce(f ->> 'kind', 'mod'),
           case when jsonb_typeof(f -> 'parts') = 'array' then f -> 'parts' end
    from jsonb_array_elements(p_files) as f;
    update public.strokalauncher_packs set revision = revision + 1 where id = p_pack_id returning revision into new_revision;
    return new_revision;
end;
$$;

grant execute on function public.strokalauncher_replace_pack_files(uuid, jsonb) to authenticated;

-- ===========================================================================
-- Comptes Stroka, amis et rooms
-- Le launcher est le seul client : il passe par les fonctions stroka_* ci-dessous (POST /rest/v1/rpc/<fonction>),
-- avec la session du joueur. Les tables restent fermées (RLS sans règle) : personne ne les lit ni ne les modifie
-- directement. Erreurs : exception dont le message est un code (« room_full », « not_allowed »…), repris tel quel
-- par l'API locale du launcher.
-- ===========================================================================
create schema if not exists strokalauncher_private;
revoke all on schema strokalauncher_private from public, anon, authenticated;

-- Profil public d'un compte : pseudo unique (3 à 20 caractères), nom affiché, présence
create table if not exists public.strokalauncher_profiles (
    id               uuid primary key references auth.users (id) on delete cascade,
    username         text check (username ~ '^[A-Za-z0-9_]{3,20}$'),
    display_name     text check (char_length(display_name) between 1 and 32),
    status           text not null default 'online' check (status in ('online', 'busy', 'invisible')),
    last_seen        timestamptz,          -- dernière synchronisation du launcher (hors ligne au-delà de 60 s)
    game             text,                 -- jeu ou pack lancé (identifiant)
    game_name        text,
    presence_state   text,                 -- statut envoyé par le jeu (POST /v1/presence)
    presence_details text,
    created_at       timestamptz not null default now()
);
create unique index if not exists strokalauncher_profiles_username_idx on public.strokalauncher_profiles (lower(username));

-- Amitiés et demandes : une ligne par paire (user_a < user_b), « accepted » à false tant que la demande attend
create table if not exists public.strokalauncher_friendships (
    user_a       uuid not null references public.strokalauncher_profiles (id) on delete cascade,
    user_b       uuid not null references public.strokalauncher_profiles (id) on delete cascade,
    requested_by uuid not null,
    accepted     boolean not null default false,
    created_at   timestamptz not null default now(),
    accepted_at  timestamptz,
    primary key (user_a, user_b),
    check (user_a < user_b),
    check (requested_by in (user_a, user_b))
);
create index if not exists strokalauncher_friendships_user_b_idx on public.strokalauncher_friendships (user_b);

-- Rooms : un groupe de joueurs d'un même jeu, créé à la demande, fermé quand le dernier membre part
create table if not exists public.strokalauncher_rooms (
    id          uuid primary key default gen_random_uuid(),
    code        text not null unique,      -- 6 caractères à partager (« K7P2QX »)
    game        text not null check (game ~ '^[a-z0-9][a-z0-9-]{0,47}$'),
    host        uuid not null references public.strokalauncher_profiles (id) on delete cascade,
    join_policy text not null default 'friends' check (join_policy in ('invite', 'friends', 'code', 'closed')),
    max_members integer not null default 8 check (max_members between 2 and 64),
    state       text not null default 'lobby' check (state in ('lobby', 'playing')),
    data        jsonb not null default '{}'::jsonb,
    created_at  timestamptz not null default now(),
    updated_at  timestamptz not null default now()
);

-- Membres : un joueur est dans une room au plus ; retiré sans nouvelles de son launcher pendant 45 s
create table if not exists public.strokalauncher_room_members (
    user_id   uuid primary key references public.strokalauncher_profiles (id) on delete cascade,
    room_id   uuid not null references public.strokalauncher_rooms (id) on delete cascade,
    ready     boolean not null default false,
    data      jsonb not null default '{}'::jsonb,
    joined_at timestamptz not null default now(),
    last_seen timestamptz not null default now()
);
create index if not exists strokalauncher_room_members_room_idx on public.strokalauncher_room_members (room_id);
create index if not exists strokalauncher_room_members_seen_idx on public.strokalauncher_room_members (last_seen);

-- Invitations : valables 15 minutes, une par room et par invité
create table if not exists public.strokalauncher_room_invites (
    id         uuid primary key default gen_random_uuid(),
    room_id    uuid not null references public.strokalauncher_rooms (id) on delete cascade,
    from_id    uuid not null references public.strokalauncher_profiles (id) on delete cascade,
    to_id      uuid not null references public.strokalauncher_profiles (id) on delete cascade,
    created_at timestamptz not null default now(),
    unique (room_id, to_id)
);
create index if not exists strokalauncher_room_invites_to_idx on public.strokalauncher_room_invites (to_id);

-- Messages d'une room (discussion et signaux du jeu), gardés une heure
create table if not exists public.strokalauncher_room_messages (
    id         bigint generated always as identity primary key,
    room_id    uuid not null references public.strokalauncher_rooms (id) on delete cascade,
    from_id    uuid not null references public.strokalauncher_profiles (id) on delete cascade,
    to_id      uuid references public.strokalauncher_profiles (id) on delete cascade, -- null : toute la room
    text       text not null default '' check (char_length(text) <= 500),
    data       jsonb,
    created_at timestamptz not null default now()
);
create index if not exists strokalauncher_room_messages_room_idx on public.strokalauncher_room_messages (room_id, id);
create index if not exists strokalauncher_room_messages_time_idx on public.strokalauncher_room_messages (created_at);

alter table public.strokalauncher_profiles enable row level security;
alter table public.strokalauncher_friendships enable row level security;
alter table public.strokalauncher_rooms enable row level security;
alter table public.strokalauncher_room_members enable row level security;
alter table public.strokalauncher_room_invites enable row level security;
alter table public.strokalauncher_room_messages enable row level security;
revoke all on public.strokalauncher_profiles, public.strokalauncher_friendships, public.strokalauncher_rooms, public.strokalauncher_room_members, public.strokalauncher_room_invites, public.strokalauncher_room_messages
    from anon, authenticated;

-- ---------- outils internes (schéma privé, invisibles depuis l'API) ----------

-- Compte de la requête, profil créé au besoin avec le pseudo demandé à l'inscription.
-- (Pas de déclencheur sur auth.users : les comptes sont communs à d'autres projets.)
create or replace function strokalauncher_private.me()
returns uuid
language plpgsql
security definer
set search_path = public
as $$
declare
    u uuid := auth.uid();
    n text;
begin
    if u is null then
        raise exception 'not_logged_in';
    end if;
    if not exists (select 1 from public.strokalauncher_profiles where id = u) then
        select raw_user_meta_data ->> 'username' into n from auth.users where id = u;
        begin
            insert into public.strokalauncher_profiles (id, username)
            values (u, case when n ~ '^[A-Za-z0-9_]{3,20}$' then n end) on conflict (id) do nothing;
        exception when unique_violation then -- pseudo pris entre-temps : le joueur en choisira un autre
            insert into public.strokalauncher_profiles (id) values (u) on conflict (id) do nothing;
        end;
    end if;
    return u;
end;
$$;

-- Comme me(), et le pseudo doit être choisi (amis, rooms)
create or replace function strokalauncher_private.me_named()
returns uuid
language plpgsql
security definer
set search_path = public
as $$
declare
    u uuid := strokalauncher_private.me();
begin
    if not exists (select 1 from public.strokalauncher_profiles where id = u and username is not null) then
        raise exception 'no_username';
    end if;
    return u;
end;
$$;

create or replace function strokalauncher_private.user_json(p public.strokalauncher_profiles)
returns jsonb
language sql
stable
as $$
    select jsonb_build_object('id', p.id, 'username', p.username, 'display_name', coalesce(p.display_name, p.username));
$$;

-- Présence vue par les amis : online, busy ou offline (invisible = offline)
create or replace function strokalauncher_private.status_of(p public.strokalauncher_profiles)
returns text
language sql
stable
as $$
    select case
        when p.status = 'invisible' or p.last_seen is null or p.last_seen < now() - interval '60 seconds' then 'offline'
        else p.status
    end;
$$;

create or replace function strokalauncher_private.are_friends(a uuid, b uuid)
returns boolean
language sql
stable
security definer
set search_path = public
as $$
    select exists (select 1 from public.strokalauncher_friendships where user_a = least(a, b) and user_b = greatest(a, b) and accepted);
$$;

-- Fusion au premier niveau : les clés de b remplacent celles de a, une clé à null est retirée
create or replace function strokalauncher_private.merge(a jsonb, b jsonb)
returns jsonb
language plpgsql
immutable
as $$
begin
    if b is null then
        return coalesce(a, '{}'::jsonb);
    end if;
    if jsonb_typeof(b) <> 'object' then
        raise exception 'bad_data';
    end if;
    return coalesce((select jsonb_object_agg(k, v) from jsonb_each(coalesce(a, '{}'::jsonb) || b) as e(k, v)
                     where v <> 'null'::jsonb), '{}'::jsonb);
end;
$$;

-- Le joueur u peut-il entrer dans la room r sans code ? (invité, ou ami de l'hôte si la room l'accepte)
create or replace function strokalauncher_private.can_join(r public.strokalauncher_rooms, u uuid, with_code boolean)
returns boolean
language sql
stable
security definer
set search_path = public
as $$
    select r.join_policy <> 'closed' and (
        exists (select 1 from public.strokalauncher_room_invites i where i.room_id = r.id and i.to_id = u
                and i.created_at > now() - interval '15 minutes')
        or (r.join_policy in ('friends', 'code') and strokalauncher_private.are_friends(u, r.host))
        or (r.join_policy = 'code' and with_code)
    );
$$;

create or replace function strokalauncher_private.room_json(p_room uuid, p_me uuid)
returns jsonb
language sql
stable
security definer
set search_path = public
as $$
    select jsonb_build_object(
        'id', r.id, 'code', r.code, 'game', r.game, 'host', r.host, 'is_host', r.host = p_me,
        'join', r.join_policy, 'max_members', r.max_members, 'state', r.state, 'data', r.data,
        'created_at', r.created_at,
        'members', coalesce((
            select jsonb_agg(strokalauncher_private.user_json(pr) || jsonb_build_object(
                       'host', m.user_id = r.host, 'ready', m.ready, 'data', m.data, 'joined_at', m.joined_at)
                   order by m.joined_at, m.user_id)
            from public.strokalauncher_room_members m join public.strokalauncher_profiles pr on pr.id = m.user_id
            where m.room_id = r.id), '[]'::jsonb))
    from public.strokalauncher_rooms r where r.id = p_room;
$$;

-- Retire un joueur de sa room : l'hôte passe au plus ancien membre, la room vide disparaît
create or replace function strokalauncher_private.leave_room(p_user uuid)
returns void
language plpgsql
security definer
set search_path = public
as $$
declare
    r uuid;
    h uuid;
begin
    delete from public.strokalauncher_room_members where user_id = p_user returning room_id into r;
    if r is null then
        return;
    end if;
    perform 1 from public.strokalauncher_rooms where id = r for update;
    if not exists (select 1 from public.strokalauncher_room_members where room_id = r) then
        delete from public.strokalauncher_rooms where id = r;
    elsif (select host from public.strokalauncher_rooms where id = r) = p_user then
        select user_id into h from public.strokalauncher_room_members where room_id = r order by joined_at, user_id limit 1;
        update public.strokalauncher_rooms set host = h, updated_at = now() where id = r;
    end if;
end;
$$;

-- Ménage : membres sans nouvelles depuis 45 s, invitations de plus de 15 min, messages de plus d'une heure
create or replace function strokalauncher_private.prune()
returns void
language plpgsql
security definer
set search_path = public
as $$
declare
    m record;
begin
    for m in select user_id from public.strokalauncher_room_members where last_seen < now() - interval '45 seconds' loop
        perform strokalauncher_private.leave_room(m.user_id);
    end loop;
    if random() < 0.1 then
        delete from public.strokalauncher_room_invites where created_at < now() - interval '15 minutes';
        delete from public.strokalauncher_room_messages where created_at < now() - interval '1 hour';
    end if;
end;
$$;

create or replace function strokalauncher_private.new_code()
returns text
language plpgsql
as $$
declare
    alphabet constant text := 'ABCDEFGHJKLMNPQRSTUVWXYZ23456789';
    c text;
begin
    loop
        c := '';
        for i in 1..6 loop
            c := c || substr(alphabet, 1 + floor(random() * 32)::int, 1);
        end loop;
        exit when not exists (select 1 from public.strokalauncher_rooms where code = c);
    end loop;
    return c;
end;
$$;

-- Room du joueur, verrouillée ; « room_not_found » s'il n'en a pas
create or replace function strokalauncher_private.my_room(p_me uuid)
returns public.strokalauncher_rooms
language plpgsql
security definer
set search_path = public
as $$
declare
    r public.strokalauncher_rooms;
begin
    select ro.* into r from public.strokalauncher_rooms ro join public.strokalauncher_room_members m on m.room_id = ro.id
    where m.user_id = p_me for update of ro;
    if r.id is null then
        raise exception 'room_not_found';
    end if;
    return r;
end;
$$;

revoke all on all functions in schema strokalauncher_private from public, anon, authenticated;

-- ---------- fonctions appelées par le launcher ----------

-- Pseudo libre ? (avant l'inscription : sans compte)
create or replace function public.strokalauncher_username_available(p_username text)
returns boolean
language sql
stable
security definer
set search_path = public
as $$
    select coalesce(p_username, '') ~ '^[A-Za-z0-9_]{3,20}$'
       and not exists (select 1 from public.strokalauncher_profiles where lower(username) = lower(p_username));
$$;

-- Pseudo et nom affiché du joueur
create or replace function public.strokalauncher_set_profile(p_username text default null, p_display_name text default null)
returns jsonb
language plpgsql
security definer
set search_path = public
as $$
declare
    u uuid := strokalauncher_private.me();
    p public.strokalauncher_profiles;
    d text := nullif(btrim(regexp_replace(coalesce(p_display_name, ''), '[[:cntrl:]]', '', 'g')), '');
begin
    if p_username is not null then
        if p_username !~ '^[A-Za-z0-9_]{3,20}$' then
            raise exception 'bad_username';
        end if;
        if exists (select 1 from public.strokalauncher_profiles where lower(username) = lower(p_username) and id <> u) then
            raise exception 'username_taken';
        end if;
        update public.strokalauncher_profiles set username = p_username where id = u;
    end if;
    if p_display_name is not null then
        update public.strokalauncher_profiles set display_name = left(d, 32) where id = u;
    end if;
    select * into p from public.strokalauncher_profiles where id = u;
    return strokalauncher_private.user_json(p) || jsonb_build_object('status', p.status);
end;
$$;

-- Synchronisation du launcher : présence, amis, demandes, invitations, room et nouveaux messages.
-- p : {"status", "game", "game_name", "state", "details", "since", "friends_hash", "invites_hash", "room_hash"}
-- Les listes ne sont renvoyées que si elles ont changé (empreinte différente de celle envoyée).
create or replace function public.strokalauncher_sync(p jsonb default '{}'::jsonb)
returns jsonb
language plpgsql
security definer
set search_path = public
as $$
declare
    u uuid := strokalauncher_private.me();
    me public.strokalauncher_profiles;
    room uuid;
    social jsonb;
    inv jsonb;
    rj jsonb;
    msgs jsonb;
    since bigint := coalesce((p ->> 'since')::bigint, 0);
    h text;
    res jsonb;
begin
    update public.strokalauncher_profiles set
        last_seen = now(),
        status = case when p ->> 'status' in ('online', 'busy', 'invisible') then p ->> 'status' else status end,
        game = nullif(left(p ->> 'game', 48), ''),
        game_name = nullif(left(p ->> 'game_name', 64), ''),
        presence_state = nullif(left(p ->> 'state', 127), ''),
        presence_details = nullif(left(p ->> 'details', 127), '')
    where id = u returning * into me;
    update public.strokalauncher_room_members set last_seen = now() where user_id = u returning room_id into room;
    perform strokalauncher_private.prune();

    res := jsonb_build_object('me', strokalauncher_private.user_json(me) || jsonb_build_object('status', me.status), 'time', now());

    -- amis (en ligne d'abord) et demandes
    select jsonb_build_object(
        'friends', coalesce(jsonb_agg(x.j order by x.rank, lower(x.j ->> 'display_name')) filter (where x.kind = 'friend'), '[]'::jsonb),
        'incoming', coalesce(jsonb_agg(x.j order by x.at desc) filter (where x.kind = 'in'), '[]'::jsonb),
        'outgoing', coalesce(jsonb_agg(x.j order by x.at desc) filter (where x.kind = 'out'), '[]'::jsonb))
    into social
    from (
        select case when not f.accepted then case when f.requested_by = u then 'out' else 'in' end else 'friend' end as kind,
               f.created_at as at,
               case strokalauncher_private.status_of(o) when 'offline' then 1 else 0 end as rank,
               case when not f.accepted then strokalauncher_private.user_json(o) || jsonb_build_object('since', f.created_at)
               else strokalauncher_private.user_json(o) || jsonb_build_object(
                   'status', strokalauncher_private.status_of(o),
                   'game', case when strokalauncher_private.status_of(o) <> 'offline' then o.game end,
                   'game_name', case when strokalauncher_private.status_of(o) <> 'offline' then o.game_name end,
                   'state', case when strokalauncher_private.status_of(o) <> 'offline' then o.presence_state end,
                   'details', case when strokalauncher_private.status_of(o) <> 'offline' then o.presence_details end,
                   'room', case when strokalauncher_private.status_of(o) <> 'offline' and r.id is not null then jsonb_build_object(
                       'id', r.id, 'game', r.game, 'max_members', r.max_members,
                       'members', (select count(*) from public.strokalauncher_room_members c where c.room_id = r.id),
                       'joinable', r.id is distinct from room and strokalauncher_private.can_join(r, u, false)
                                   and (select count(*) from public.strokalauncher_room_members c where c.room_id = r.id) < r.max_members)
                   end)
               end as j
        from public.strokalauncher_friendships f
        join public.strokalauncher_profiles o on o.id = case when f.user_a = u then f.user_b else f.user_a end
        left join public.strokalauncher_room_members om on om.user_id = o.id
        left join public.strokalauncher_rooms r on r.id = om.room_id
        where f.user_a = u or f.user_b = u
    ) x;
    h := md5(social::text);
    res := res || jsonb_build_object('friends_hash', h);
    if h is distinct from p ->> 'friends_hash' then
        res := res || social;
    end if;

    -- invitations reçues
    select coalesce(jsonb_agg(jsonb_build_object(
               'id', i.id, 'room', r.id, 'game', r.game, 'from', strokalauncher_private.user_json(f),
               'members', (select count(*) from public.strokalauncher_room_members c where c.room_id = r.id), 'max_members', r.max_members,
               'created_at', i.created_at, 'expires_at', i.created_at + interval '15 minutes')
           order by i.created_at desc), '[]'::jsonb)
    into inv
    from public.strokalauncher_room_invites i join public.strokalauncher_rooms r on r.id = i.room_id join public.strokalauncher_profiles f on f.id = i.from_id
    where i.to_id = u and i.created_at > now() - interval '15 minutes' and r.id is distinct from room;
    h := md5(inv::text);
    res := res || jsonb_build_object('invites_hash', h);
    if h is distinct from p ->> 'invites_hash' then
        res := res || jsonb_build_object('invites', inv);
    end if;

    -- room et messages
    rj := case when room is not null then strokalauncher_private.room_json(room, u) end;
    h := md5(coalesce(rj::text, 'null'));
    res := res || jsonb_build_object('room_hash', h);
    if h is distinct from p ->> 'room_hash' then
        res := res || jsonb_build_object('room', coalesce(rj, 'null'::jsonb));
    end if;
    if room is not null then
        select coalesce(jsonb_agg(m.j order by m.id), '[]'::jsonb) into msgs
        from (
            select rm.id, jsonb_build_object('id', rm.id, 'room', rm.room_id, 'from', strokalauncher_private.user_json(f),
                                             'to', rm.to_id, 'text', rm.text, 'data', rm.data, 'at', rm.created_at) as j
            from public.strokalauncher_room_messages rm join public.strokalauncher_profiles f on f.id = rm.from_id
            where rm.room_id = room and rm.id > since and (rm.to_id is null or rm.to_id = u or rm.from_id = u)
            order by rm.id desc
            limit 100
        ) m;
        res := res || jsonb_build_object('messages', msgs);
    end if;
    return res;
end;
$$;

-- Hors ligne tout de suite (le launcher se ferme ou le compte se déconnecte) : quitte aussi la room
create or replace function public.strokalauncher_sign_off()
returns void
language plpgsql
security definer
set search_path = public
as $$
declare
    u uuid := strokalauncher_private.me();
begin
    perform strokalauncher_private.leave_room(u);
    update public.strokalauncher_profiles set last_seen = null, game = null, game_name = null, presence_state = null, presence_details = null
    where id = u;
end;
$$;

-- Demande d'ami par pseudo (ou identifiant) ; accepte directement si l'autre l'avait déjà demandé.
-- Renvoie « sent » ou « accepted ».
create or replace function public.strokalauncher_friend_request(p_username text default null, p_user uuid default null)
returns text
language plpgsql
security definer
set search_path = public
as $$
declare
    u uuid := strokalauncher_private.me_named();
    t uuid;
    f public.strokalauncher_friendships;
begin
    if p_user is not null then
        select id into t from public.strokalauncher_profiles where id = p_user and username is not null;
    else
        select id into t from public.strokalauncher_profiles where lower(username) = lower(btrim(coalesce(p_username, '')));
    end if;
    if t is null then
        raise exception 'user_not_found';
    end if;
    if t = u then
        raise exception 'not_allowed';
    end if;
    select * into f from public.strokalauncher_friendships where user_a = least(u, t) and user_b = greatest(u, t) for update;
    if f.user_a is not null then
        if f.accepted then
            raise exception 'already_friends';
        end if;
        if f.requested_by = t then
            update public.strokalauncher_friendships set accepted = true, accepted_at = now() where user_a = f.user_a and user_b = f.user_b;
            return 'accepted';
        end if;
        return 'sent';
    end if;
    if (select count(*) from public.strokalauncher_friendships where requested_by = u and not accepted) >= 50 then
        raise exception 'rate_limited';
    end if;
    if (select count(*) from public.strokalauncher_friendships where (user_a = u or user_b = u) and accepted) >= 500 then
        raise exception 'not_allowed';
    end if;
    insert into public.strokalauncher_friendships (user_a, user_b, requested_by) values (least(u, t), greatest(u, t), u);
    return 'sent';
end;
$$;

create or replace function public.strokalauncher_friend_accept(p_user uuid)
returns void
language plpgsql
security definer
set search_path = public
as $$
declare
    u uuid := strokalauncher_private.me_named();
begin
    update public.strokalauncher_friendships set accepted = true, accepted_at = now()
    where user_a = least(u, p_user) and user_b = greatest(u, p_user) and not accepted and requested_by = p_user;
    if not found then
        raise exception 'not_found';
    end if;
end;
$$;

-- Retire un ami, refuse une demande reçue ou annule une demande envoyée
create or replace function public.strokalauncher_friend_remove(p_user uuid)
returns void
language plpgsql
security definer
set search_path = public
as $$
declare
    u uuid := strokalauncher_private.me();
begin
    delete from public.strokalauncher_friendships where user_a = least(u, p_user) and user_b = greatest(u, p_user);
    if not found then
        raise exception 'not_found';
    end if;
end;
$$;

-- Nouvelle room pour un jeu (quitte la room actuelle). p_join : invite, friends, code ou closed
create or replace function public.strokalauncher_room_create(p_game text, p_join text default 'friends', p_max integer default 8,
                                                     p_data jsonb default '{}'::jsonb)
returns jsonb
language plpgsql
security definer
set search_path = public
as $$
declare
    u uuid := strokalauncher_private.me_named();
    rid uuid;
begin
    if coalesce(p_game, '') !~ '^[a-z0-9][a-z0-9-]{0,47}$' then
        raise exception 'bad_request';
    end if;
    if coalesce(p_join, 'friends') not in ('invite', 'friends', 'code', 'closed') or coalesce(p_max, 8) not between 2 and 64 then
        raise exception 'bad_request';
    end if;
    if octet_length(coalesce(p_data, '{}'::jsonb)::text) > 16384 then
        raise exception 'too_large';
    end if;
    perform strokalauncher_private.leave_room(u);
    insert into public.strokalauncher_rooms (code, game, host, join_policy, max_members, data)
    values (strokalauncher_private.new_code(), p_game, u, coalesce(p_join, 'friends'), coalesce(p_max, 8),
            strokalauncher_private.merge('{}'::jsonb, coalesce(p_data, '{}'::jsonb)))
    returning id into rid;
    insert into public.strokalauncher_room_members (user_id, room_id) values (u, rid);
    return strokalauncher_private.room_json(rid, u);
end;
$$;

-- Entre dans une room (par identifiant, ou par code). p_game : jeu qui le demande (null : le launcher, tout jeu)
create or replace function public.strokalauncher_room_join(p_room uuid default null, p_code text default null, p_game text default null)
returns jsonb
language plpgsql
security definer
set search_path = public
as $$
declare
    u uuid := strokalauncher_private.me_named();
    r public.strokalauncher_rooms;
begin
    if p_room is not null then
        select * into r from public.strokalauncher_rooms where id = p_room for update;
    else
        select * into r from public.strokalauncher_rooms where code = upper(btrim(coalesce(p_code, ''))) for update;
    end if;
    if r.id is null then
        raise exception 'room_not_found';
    end if;
    if p_game is not null and r.game <> p_game then
        raise exception 'wrong_game';
    end if;
    if exists (select 1 from public.strokalauncher_room_members where user_id = u and room_id = r.id) then
        return strokalauncher_private.room_json(r.id, u);
    end if;
    if not strokalauncher_private.can_join(r, u, p_code is not null) then
        raise exception 'not_allowed';
    end if;
    if (select count(*) from public.strokalauncher_room_members where room_id = r.id) >= r.max_members then
        raise exception 'room_full';
    end if;
    perform strokalauncher_private.leave_room(u);
    insert into public.strokalauncher_room_members (user_id, room_id) values (u, r.id);
    delete from public.strokalauncher_room_invites where room_id = r.id and to_id = u;
    return strokalauncher_private.room_json(r.id, u);
end;
$$;

create or replace function public.strokalauncher_room_leave()
returns void
language plpgsql
security definer
set search_path = public
as $$
begin
    perform strokalauncher_private.leave_room(strokalauncher_private.me());
end;
$$;

-- Réglages de la room (hôte seulement) : {"data": {…} (fusionnées), "join", "max_members", "state"}
create or replace function public.strokalauncher_room_update(p jsonb)
returns jsonb
language plpgsql
security definer
set search_path = public
as $$
declare
    u uuid := strokalauncher_private.me();
    r public.strokalauncher_rooms := strokalauncher_private.my_room(u);
    d jsonb;
begin
    if r.host <> u then
        raise exception 'not_allowed';
    end if;
    d := strokalauncher_private.merge(r.data, p -> 'data');
    if octet_length(d::text) > 16384 then
        raise exception 'too_large';
    end if;
    if p ? 'join' and (p ->> 'join') not in ('invite', 'friends', 'code', 'closed') then
        raise exception 'bad_request';
    end if;
    if p ? 'state' and (p ->> 'state') not in ('lobby', 'playing') then
        raise exception 'bad_request';
    end if;
    if p ? 'max_members' and (jsonb_typeof(p -> 'max_members') <> 'number' or (p ->> 'max_members')::numeric not between 2 and 64) then
        raise exception 'bad_request';
    end if;
    update public.strokalauncher_rooms set
        data = d,
        join_policy = coalesce(p ->> 'join', join_policy),
        state = coalesce(p ->> 'state', state),
        max_members = coalesce((p ->> 'max_members')::numeric::int, max_members),
        updated_at = now()
    where id = r.id;
    return strokalauncher_private.room_json(r.id, u);
end;
$$;

-- Son propre état dans la room : {"ready": true, "data": {…} (fusionnées)}
create or replace function public.strokalauncher_room_set_member(p jsonb)
returns jsonb
language plpgsql
security definer
set search_path = public
as $$
declare
    u uuid := strokalauncher_private.me();
    r public.strokalauncher_rooms := strokalauncher_private.my_room(u);
    d jsonb;
begin
    select strokalauncher_private.merge(data, p -> 'data') into d from public.strokalauncher_room_members where user_id = u;
    if octet_length(d::text) > 4096 then
        raise exception 'too_large';
    end if;
    if p ? 'ready' and jsonb_typeof(p -> 'ready') <> 'boolean' then
        raise exception 'bad_request';
    end if;
    update public.strokalauncher_room_members set data = d, ready = coalesce((p ->> 'ready')::boolean, ready) where user_id = u;
    return strokalauncher_private.room_json(r.id, u);
end;
$$;

-- Hôte : retirer un membre, ou lui passer le rôle d'hôte
create or replace function public.strokalauncher_room_kick(p_user uuid)
returns jsonb
language plpgsql
security definer
set search_path = public
as $$
declare
    u uuid := strokalauncher_private.me();
    r public.strokalauncher_rooms := strokalauncher_private.my_room(u);
begin
    if r.host <> u or p_user = u then
        raise exception 'not_allowed';
    end if;
    if not exists (select 1 from public.strokalauncher_room_members where user_id = p_user and room_id = r.id) then
        raise exception 'not_found';
    end if;
    perform strokalauncher_private.leave_room(p_user);
    delete from public.strokalauncher_room_invites where room_id = r.id and to_id = p_user;
    return strokalauncher_private.room_json(r.id, u);
end;
$$;

create or replace function public.strokalauncher_room_transfer(p_user uuid)
returns jsonb
language plpgsql
security definer
set search_path = public
as $$
declare
    u uuid := strokalauncher_private.me();
    r public.strokalauncher_rooms := strokalauncher_private.my_room(u);
begin
    if r.host <> u then
        raise exception 'not_allowed';
    end if;
    if not exists (select 1 from public.strokalauncher_room_members where user_id = p_user and room_id = r.id) then
        raise exception 'not_found';
    end if;
    update public.strokalauncher_rooms set host = p_user, updated_at = now() where id = r.id;
    return strokalauncher_private.room_json(r.id, u);
end;
$$;

-- Invite un ami dans sa room (valable 15 minutes). Renvoie l'identifiant de l'invitation.
create or replace function public.strokalauncher_room_invite(p_user uuid)
returns uuid
language plpgsql
security definer
set search_path = public
as $$
declare
    u uuid := strokalauncher_private.me_named();
    r public.strokalauncher_rooms := strokalauncher_private.my_room(u);
    iid uuid;
begin
    if not strokalauncher_private.are_friends(u, p_user) then
        raise exception 'not_friend';
    end if;
    if r.join_policy = 'closed' then
        raise exception 'not_allowed';
    end if;
    if exists (select 1 from public.strokalauncher_room_members where user_id = p_user and room_id = r.id) then
        raise exception 'already_member';
    end if;
    if (select count(*) from public.strokalauncher_room_members where room_id = r.id) >= r.max_members then
        raise exception 'room_full';
    end if;
    insert into public.strokalauncher_room_invites (room_id, from_id, to_id) values (r.id, u, p_user)
    on conflict (room_id, to_id) do update set from_id = excluded.from_id, created_at = now()
    returning id into iid;
    return iid;
end;
$$;

create or replace function public.strokalauncher_invite_decline(p_invite uuid)
returns void
language plpgsql
security definer
set search_path = public
as $$
begin
    delete from public.strokalauncher_room_invites where id = p_invite and to_id = strokalauncher_private.me();
    if not found then
        raise exception 'not_found';
    end if;
end;
$$;

-- Message dans la room (texte de 500 caractères au plus, données JSON de 4 Ko au plus), à tous ou à un membre
create or replace function public.strokalauncher_room_message(p_text text default '', p_data jsonb default null, p_to uuid default null)
returns bigint
language plpgsql
security definer
set search_path = public
as $$
declare
    u uuid := strokalauncher_private.me();
    r uuid;
    mid bigint;
begin
    select room_id into r from public.strokalauncher_room_members where user_id = u;
    if r is null then
        raise exception 'room_not_found';
    end if;
    if char_length(coalesce(p_text, '')) > 500 or octet_length(coalesce(p_data, 'null'::jsonb)::text) > 4096 then
        raise exception 'too_large';
    end if;
    if coalesce(p_text, '') = '' and p_data is null then
        raise exception 'bad_request';
    end if;
    if p_to is not null and not exists (select 1 from public.strokalauncher_room_members where user_id = p_to and room_id = r) then
        raise exception 'not_found';
    end if;
    if (select count(*) from public.strokalauncher_room_messages where from_id = u and created_at > now() - interval '10 seconds') >= 20 then
        raise exception 'rate_limited';
    end if;
    insert into public.strokalauncher_room_messages (room_id, from_id, to_id, text, data)
    values (r, u, p_to, coalesce(p_text, ''), p_data)
    returning id into mid;
    return mid;
end;
$$;

revoke all on function public.strokalauncher_username_available(text), public.strokalauncher_set_profile(text, text), public.strokalauncher_sync(jsonb),
    public.strokalauncher_sign_off(), public.strokalauncher_friend_request(text, uuid), public.strokalauncher_friend_accept(uuid),
    public.strokalauncher_friend_remove(uuid), public.strokalauncher_room_create(text, text, integer, jsonb),
    public.strokalauncher_room_join(uuid, text, text), public.strokalauncher_room_leave(), public.strokalauncher_room_update(jsonb),
    public.strokalauncher_room_set_member(jsonb), public.strokalauncher_room_kick(uuid), public.strokalauncher_room_transfer(uuid),
    public.strokalauncher_room_invite(uuid), public.strokalauncher_invite_decline(uuid), public.strokalauncher_room_message(text, jsonb, uuid)
    from public, anon;
grant execute on function public.strokalauncher_username_available(text) to anon, authenticated;
grant execute on function public.strokalauncher_set_profile(text, text), public.strokalauncher_sync(jsonb), public.strokalauncher_sign_off(),
    public.strokalauncher_friend_request(text, uuid), public.strokalauncher_friend_accept(uuid), public.strokalauncher_friend_remove(uuid),
    public.strokalauncher_room_create(text, text, integer, jsonb), public.strokalauncher_room_join(uuid, text, text), public.strokalauncher_room_leave(),
    public.strokalauncher_room_update(jsonb), public.strokalauncher_room_set_member(jsonb), public.strokalauncher_room_kick(uuid),
    public.strokalauncher_room_transfer(uuid), public.strokalauncher_room_invite(uuid), public.strokalauncher_invite_decline(uuid),
    public.strokalauncher_room_message(text, jsonb, uuid)
    to authenticated;
