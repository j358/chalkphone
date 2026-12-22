-- A registration lasts at most 10 minutes, whatever a device asks for, so a phone that goes quiet drops out of
-- ps_contacts soon enough for the registration alert (FR-OPS-005). ChalkPhones ask for 5.
UPDATE public.ps_aors SET maximum_expiration = 600 WHERE maximum_expiration IS NULL OR maximum_expiration > 600;
