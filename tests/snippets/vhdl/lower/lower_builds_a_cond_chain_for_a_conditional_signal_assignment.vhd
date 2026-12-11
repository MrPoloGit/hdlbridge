entity e is
  port (sel : in std_logic; busy : in std_logic;
        a : in std_logic; b : in std_logic; c : in std_logic;
        y : out std_logic);
end e;
architecture rtl of e is
begin
  y <= a when sel = '1' else b when busy = '1' else c;
end rtl;
