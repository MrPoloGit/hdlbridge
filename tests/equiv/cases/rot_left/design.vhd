entity rot_left is
    port (
        a : in  std_logic_vector(7 downto 0);
        y : out std_logic_vector(7 downto 0)
    );
end rot_left;

architecture rtl of rot_left is
begin
    y <= std_logic_vector(rotate_left(unsigned(a), 3));
end rtl;
