entity e is
  port (ctrl : in bus_t);
end e;
architecture rtl of e is
  type bus_t is record
    valid : std_logic;
  end record;
begin
end rtl;
