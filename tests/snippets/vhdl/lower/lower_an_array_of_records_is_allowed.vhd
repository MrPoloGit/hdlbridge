entity e is end e;
architecture rtl of e is
  type bus_t is record
    valid : std_logic;
  end record;
  type history_t is array (0 to 3) of bus_t;
  signal history : history_t;
begin
end rtl;
