-- Hang up a call whose audio has stopped for 30 s (asterisk.md §2). A phone that loses power or its TLS
-- connection can't send BYE, so without this the other party stays on an open line. Not applied on hold.
UPDATE public.ps_endpoints SET rtp_timeout = 30 WHERE rtp_timeout IS NULL;
