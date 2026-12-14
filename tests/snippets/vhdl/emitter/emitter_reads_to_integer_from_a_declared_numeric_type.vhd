entity e is
    port (
        u    : in  unsigned(3 downto 0);
        s    : in  signed(3 downto 0);
        mem  : in  std_logic_vector(15 downto 0);
        x, y : out std_logic
    );
end entity;

architecture rtl of e is
begin
    x <= mem(to_integer(u));
    y <= '1' when to_integer(s) < to_integer(u) else '0';
end architecture;
