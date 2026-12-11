entity e is
  port (y : out std_logic);
end e;
architecture rtl of e is
  type bus_t is record
    valid : std_logic;
  end record;
  signal ctrl : bus_t;
begin
  y <= ctrl.nope;
end rtl;
