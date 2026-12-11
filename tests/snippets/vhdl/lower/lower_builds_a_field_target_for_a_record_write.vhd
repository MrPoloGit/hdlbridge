entity e is
  port (din : in std_logic_vector(7 downto 0));
end e;
architecture rtl of e is
  type bus_t is record
    valid : std_logic;
    data : std_logic_vector(7 downto 0);
  end record;
  signal ctrl : bus_t;
begin
  ctrl.data <= din;
end rtl;
