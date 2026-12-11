entity cond_assign_mux is
    port (
        sel  : in  std_logic;
        busy : in  std_logic;
        a    : in  std_logic_vector(7 downto 0);
        b    : in  std_logic_vector(7 downto 0);
        c    : in  std_logic_vector(7 downto 0);
        y    : out std_logic_vector(7 downto 0)
    );
end entity cond_assign_mux;

architecture rtl of cond_assign_mux is
begin
    y <= a when sel = '1' else b when busy = '1' else c;
end architecture rtl;
